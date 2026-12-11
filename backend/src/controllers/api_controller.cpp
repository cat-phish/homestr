#include "homestr/controllers/api_controller.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include <crow.h>

#include <nlohmann/json.hpp>

#include "homestr/models/automation_rule.hpp"
#include "homestr/services/database.hpp"

namespace homestr {
namespace {

// CROW_ROUTE needs a literal, so the /api/v1 prefix is spelled out per route
// rather than composed from a constant.
crow::response jsonResponse(int code, const nlohmann::json& body) {
  crow::response response(code, body.dump());
  response.set_header("Content-Type", "application/json");
  return response;
}

crow::response errorResponse(int code, const std::string& message) {
  return jsonResponse(code, {{"error", message}});
}

crow::response lightTimerResponse(const LightTimerWriteResult& result, bool creating) {
  switch (result.status) {
    case LightTimerWriteStatus::Saved:
      return jsonResponse(creating ? 201 : 200, result.timer.toJson());
    case LightTimerWriteStatus::Invalid:
      return errorResponse(400, "choose a light and a duration of 1–86400 seconds");
    case LightTimerWriteStatus::NotFound:
      return errorResponse(404, creating ? "unknown device" : "unknown light timer");
    case LightTimerWriteStatus::Conflict:
      return errorResponse(409, creating ? "this light already has an active timer"
                                         : "this timer is no longer pending");
    case LightTimerWriteStatus::Forbidden:
      return errorResponse(403, "only the timer creator or an administrator can cancel it");
    case LightTimerWriteStatus::StorageError:
      return errorResponse(503, "could not save light timer");
  }
  return errorResponse(500, "unexpected light timer status");
}

// Parses a request body, returning nullopt (and letting the caller answer 400)
// on malformed JSON.
std::optional<nlohmann::json> parseBody(const crow::request& request) {
  nlohmann::json parsed = nlohmann::json::parse(request.body, nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return std::nullopt;
  }
  return parsed;
}

crow::response roomWriteResponse(HomeStr& hub, std::optional<bool> saved, int status) {
  if (!saved) {
    return errorResponse(503, "could not save the room layout");
  }
  if (!*saved) {
    return errorResponse(404, "room or device not found in this household");
  }
  return jsonResponse(status, hub.roomLayout());
}

std::optional<std::string> roomLabel(const nlohmann::json& value) {
  if (!value.is_string()) {
    return std::nullopt;
  }
  const auto& label = value.get_ref<const std::string&>();
  const auto first = label.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return std::string{};
  }
  const auto trimmed = label.substr(first, label.find_last_not_of(" \t\r\n") - first + 1);
  const auto length = std::count_if(trimmed.begin(), trimmed.end(),
                                    [](unsigned char byte) { return (byte & 0xc0) != 0x80; });
  if (length > 100 || trimmed.find('\0') != std::string::npos) {
    return std::nullopt;
  }
  return trimmed;
}

// Cheap structural check on an already-normalized email: one '@' with text on
// both sides, a dotted domain, printable ASCII only. Delivery is never verified.
bool isPlausibleEmail(const std::string& email) {
  const auto at = email.find('@');
  if (email.size() > 255 || at == std::string::npos || at == 0 || at + 1 >= email.size() ||
      email.find('@', at + 1) != std::string::npos) {
    return false;
  }
  const auto dot = email.find('.', at + 1);
  if (dot == std::string::npos || dot == at + 1 || email.back() == '.') {
    return false;
  }
  return std::all_of(email.begin(), email.end(),
                     [](unsigned char byte) { return byte > 0x20 && byte < 0x7f; });
}

crow::response saveRoomRequest(HomeStr& hub, const crow::request& request,
                               const std::optional<std::string>& id = std::nullopt) {
  const auto body = parseBody(request);
  if (!body || !body->contains("name")) {
    return errorResponse(400, "room name is required");
  }
  const auto name = roomLabel(body->at("name"));
  const auto floor = body->value("floor", nlohmann::json(nullptr));
  const auto floorLabel = floor.is_null() ? std::optional<std::string>{""} : roomLabel(floor);
  if (!name || name->empty() || !floorLabel) {
    return errorResponse(400, "enter a room name and optional floor label of up to 100 characters");
  }
  return roomWriteResponse(hub,
                           hub.saveRoom(id, *name, floorLabel->empty() ? std::nullopt : floorLabel),
                           id ? 200 : 201);
}

crow::response saveRuleRequest(HomeStr& hub, const crow::request& request,
                               const std::optional<std::string>& ruleId = std::nullopt) {
  const std::optional<nlohmann::json> body = parseBody(request);
  if (!body) {
    return errorResponse(400, "malformed JSON body");
  }
  if ((!ruleId && (!body->contains("id") || !body->at("id").is_string())) ||
      (ruleId && (!body->contains("triggerType") || !body->contains("trigger") ||
                  !body->contains("actions"))) ||
      !body->contains("name") || !body->at("name").is_string() ||
      (body->contains("enabled") && !body->at("enabled").is_boolean()) ||
      (body->contains("triggerType") && !body->at("triggerType").is_string()) ||
      (body->contains("trigger") && !body->at("trigger").is_object()) ||
      (body->contains("actions") && !body->at("actions").is_array())) {
    return errorResponse(400, "invalid rule fields");
  }
  const auto type = body->value("triggerType", std::string{"MANUAL"});
  if (type != "MANUAL" && type != "SCHEDULE" && type != "DEVICE_STATE") {
    return errorResponse(400, "unsupported trigger type");
  }
  for (const auto& action : body->value("actions", nlohmann::json::array())) {
    if (!action.is_object() || !action.contains("deviceId") || !action.at("deviceId").is_string() ||
        !action.contains("command") || !action.at("command").is_string() ||
        (action.contains("params") && !action.at("params").is_object())) {
      return errorResponse(400, "invalid rule action");
    }
    if (action.contains("delaySeconds") &&
        (!action.at("delaySeconds").is_number_integer() || action.at("delaySeconds") < 0 ||
         action.at("delaySeconds") > MAX_ACTION_DELAY_SECONDS)) {
      return errorResponse(400, "an action delay must be a whole number of seconds from 0 to " +
                                    std::to_string(MAX_ACTION_DELAY_SECONDS));
    }
  }
  const std::string id = ruleId ? *ruleId : body->value("id", std::string{});
  const std::string name = body->value("name", std::string{});
  const auto nameLength = std::count_if(name.begin(), name.end(),
                                        [](unsigned char byte) { return (byte & 0xc0) != 0x80; });
  if (id.empty() || name.empty() || (ruleId && nameLength > 100)) {
    return errorResponse(400, "a valid rule id and name are required");
  }

  AutomationRule rule{id, name, parseTriggerType(type),
                      body->value("trigger", nlohmann::json::object()),
                      body->value("condition", nlohmann::json(nullptr))};
  for (const nlohmann::json& entry : body->value("actions", nlohmann::json::array())) {
    rule.addAction(RuleAction{
        entry.value("deviceId", std::string{}), entry.value("command", std::string{}),
        entry.value("params", nlohmann::json::object()), entry.value("delaySeconds", 0)});
  }
  if (!ruleId && !body->value("enabled", true)) {
    rule.disable();
  }

  const auto result = ruleId ? hub.updateRule(std::move(rule)) : hub.addRule(std::move(rule));
  if (result.status == RuleWriteStatus::NotFound) {
    return errorResponse(404, "unknown rule " + id);
  }
  if (result.status == RuleWriteStatus::InvalidTrigger) {
    return errorResponse(400, result.error);
  }
  if (result.status == RuleWriteStatus::Duplicate) {
    return errorResponse(409, "rule " + id + " already exists");
  }
  if (!result) {
    return errorResponse(503, "could not save rule");
  }
  return jsonResponse(ruleId ? 200 : 201, result.rule);
}

}  // namespace

void ApiController::broadcast(const std::string& payload) {
  const std::lock_guard<std::mutex> lock(clientsMutex_);
  for (const auto& [client, hash] : clients_) {
    if (auth_.validateHash(hash)) {
      client->send_text(payload);
    } else {
      client->close("Session expired", 4001);
    }
  }
}

void ApiController::expireClients() {
  const std::lock_guard<std::mutex> lock(clientsMutex_);
  for (const auto& [client, hash] : clients_) {
    if (!auth_.validateHash(hash)) {
      client->close("Session expired", 4001);
    }
  }
}

void ApiController::registerRoutes(App& app) {
  app.get_middleware<AuthMiddleware>().auth = &auth_;
  hub_.setEventSink([this](const nlohmann::json& event) { broadcast(event.dump()); });
  app.tick(std::chrono::seconds(1), [this] {
    expireClients();
    try {
      hub_.tickSchedules(Schedule::now());
    } catch (const std::exception& error) {
      std::cerr << "[scheduler] " << error.what() << '\n';
    }
  });
  // --- Health -------------------------------------------------------------
  CROW_ROUTE(app, "/healthz")
  ([this] {
    return jsonResponse(
        200, {{"status", "ok"}, {"database", hub_.database().isConnected() ? "up" : "down"}});
  });

  // --- Login --------------------------------------------------------------
  CROW_ROUTE(app, "/api/v1/auth/login")
      .methods(crow::HTTPMethod::POST)([this](const crow::request& request) {
        const std::optional<nlohmann::json> body = parseBody(request);
        if (!body) {
          return errorResponse(400, "malformed JSON body");
        }
        if (!body->contains("email") || !(*body)["email"].is_string() ||
            !body->contains("password") || !(*body)["password"].is_string()) {
          return errorResponse(400, "email and password must be strings");
        }
        const std::string email = body->value("email", std::string{});
        const std::string password = body->value("password", std::string{});
        if (email.empty() || email.size() > 255 || password.size() < 8 || password.size() > 1024) {
          return errorResponse(400, "email and a password of 8 to 1024 bytes are required");
        }

        const auto session = auth_.login(email, password);
        if (!session) {
          return errorResponse(401, "invalid credentials");
        }
        auto response = jsonResponse(
            200, {{"token", session->token}, {"user", session->user.toUser().toJson()}});
        response.set_header("Cache-Control", "no-store");
        return response;
      });

  CROW_ROUTE(app, "/api/v1/auth/register")
      .methods(crow::HTTPMethod::POST)([this](const crow::request& request) {
        const std::optional<nlohmann::json> body = parseBody(request);
        if (!body) {
          return errorResponse(400, "malformed JSON body");
        }
        for (const char* field : {"name", "email", "password"}) {
          if (!body->contains(field) || !(*body)[field].is_string()) {
            return errorResponse(400, "name, email and password must be strings");
          }
        }
        // roomLabel trims and bounds a label to 100 characters, which suits a display name.
        const auto name = roomLabel((*body)["name"]);
        const std::string email = AuthService::normalizeEmail(body->at("email").get<std::string>());
        const std::string password = body->at("password").get<std::string>();
        if (!name || name->empty()) {
          return errorResponse(400, "enter a name of up to 100 characters");
        }
        if (!isPlausibleEmail(email)) {
          return errorResponse(400, "enter a valid email address of up to 255 characters");
        }
        if (password.size() < 8 || password.size() > 1024) {
          return errorResponse(400, "a password of 8 to 1024 bytes is required");
        }

        const auto result = auth_.registerUser(*name, email, password, hub_.householdId());
        if (result.status == RegisterStatus::EmailTaken) {
          return errorResponse(409, "an account with this email already exists");
        }
        if (!result.session) {
          return errorResponse(503, "could not create the account");
        }
        auto response = jsonResponse(201, {{"token", result.session->token},
                                           {"user", result.session->user.toUser().toJson()}});
        response.set_header("Cache-Control", "no-store");
        return response;
      });

  CROW_ROUTE(app, "/api/v1/auth/me")
  ([&app](const crow::request& request) {
    auto response =
        jsonResponse(200, app.get_context<AuthMiddleware>(request).user->toUser().toJson());
    response.set_header("Cache-Control", "no-store");
    return response;
  });

  CROW_ROUTE(app, "/api/v1/auth/me")
      .methods(crow::HTTPMethod::PATCH)([this, &app](const crow::request& request) {
        const std::optional<nlohmann::json> body = parseBody(request);
        if (!body) {
          return errorResponse(400, "malformed JSON body");
        }
        ProfileChange change;
        for (const char* field : {"name", "email", "newPassword", "currentPassword"}) {
          if (body->contains(field) && !body->at(field).is_string()) {
            return errorResponse(400, std::string{field} + " must be a string");
          }
        }
        if (body->contains("name")) {
          const auto name = roomLabel(body->at("name"));
          if (!name || name->empty()) {
            return errorResponse(400, "enter a name of up to 100 characters");
          }
          change.name = *name;
        }
        if (body->contains("email")) {
          change.email = AuthService::normalizeEmail(body->at("email").get<std::string>());
          if (!isPlausibleEmail(*change.email)) {
            return errorResponse(400, "enter a valid email address of up to 255 characters");
          }
        }
        if (body->contains("newPassword")) {
          change.newPassword = body->at("newPassword").get<std::string>();
          if (change.newPassword->size() < 8 || change.newPassword->size() > 1024) {
            return errorResponse(400, "a password of 8 to 1024 bytes is required");
          }
        }
        change.currentPassword = body->value("currentPassword", std::string{});
        if (change.currentPassword.size() > 1024) {
          return errorResponse(400, "currentPassword must be at most 1024 bytes");
        }
        if (!change.name && !change.email && !change.newPassword) {
          return errorResponse(400, "provide a name, email or newPassword to change");
        }

        const auto& user = app.get_context<AuthMiddleware>(request).user;
        const auto result = auth_.updateProfile(*user, change);
        switch (result.status) {
          case AccountChangeStatus::Changed:
            break;
          case AccountChangeStatus::WrongPassword:
            // 403, not 401: a 401 would make the WebUI drop a perfectly valid session.
            return errorResponse(403, "the current password is incorrect");
          case AccountChangeStatus::Forbidden:
            return errorResponse(403, "the administrator's email cannot be changed");
          case AccountChangeStatus::EmailTaken:
            return errorResponse(409, "an account with this email already exists");
          case AccountChangeStatus::StorageError:
            return errorResponse(503, "could not save the profile");
        }
        nlohmann::json payload{{"user", result.user->toUser().toJson()}};
        if (result.token) {
          payload["token"] = *result.token;
        }
        if (change.newPassword) {
          expireClients();  // sockets opened with the revoked sessions
        }
        auto response = jsonResponse(200, payload);
        response.set_header("Cache-Control", "no-store");
        return response;
      });

  CROW_ROUTE(app, "/api/v1/auth/me")
      .methods(crow::HTTPMethod::DELETE)([this, &app](const crow::request& request) {
        const std::optional<nlohmann::json> body = parseBody(request);
        if (!body || !body->contains("password") || !body->at("password").is_string()) {
          return errorResponse(400, "password must be a string");
        }
        const auto password = body->at("password").get<std::string>();
        if (password.size() > 1024) {
          return errorResponse(400, "password must be at most 1024 bytes");
        }
        const auto& user = app.get_context<AuthMiddleware>(request).user;
        switch (auth_.deleteAccount(*user, password)) {
          case AccountChangeStatus::Changed:
            expireClients();
            return crow::response(204);
          case AccountChangeStatus::WrongPassword:
            return errorResponse(403, "the password is incorrect");
          case AccountChangeStatus::Forbidden:
            return errorResponse(403, "the administrator account cannot be deleted");
          case AccountChangeStatus::EmailTaken:
          case AccountChangeStatus::StorageError:
            break;
        }
        return errorResponse(503, "could not delete the account");
      });

  CROW_ROUTE(app, "/api/v1/auth/logout")
      .methods(crow::HTTPMethod::POST)([this](const crow::request& request) {
        if (!auth_.logout(requestToken(request))) {
          return errorResponse(503, "could not close session");
        }
        expireClients();
        return crow::response(204);
      });

  // --- Dashboard ----------------------------------------------------------
  CROW_ROUTE(app, "/api/v1/dashboard")
  ([this] { return jsonResponse(200, hub_.dashboard()); });

  // --- Devices ------------------------------------------------------------
  CROW_ROUTE(app, "/api/v1/devices")
  ([this] { return jsonResponse(200, {{"devices", hub_.devices().snapshot()}}); });

  CROW_ROUTE(app, "/api/v1/devices/discover")
  ([this] {
    try {
      nlohmann::json discovered = nlohmann::json::array();
      for (const DeviceRecord& record : hub_.devices().discover()) {
        auto metadata = record.metadata;
        metadata.erase("username");
        metadata.erase("url");
        discovered.push_back({{"id", record.id},
                              {"name", record.name},
                              {"ipAddress", record.ipAddress},
                              {"type", record.deviceType},
                              {"status", record.status},
                              {"attributes", record.attributes},
                              {"metadata", std::move(metadata)}});
      }
      return jsonResponse(200, {{"discovered", std::move(discovered)}});
    } catch (const DiscoveryError& error) {
      return errorResponse(503, error.what());
    }
  });

  CROW_ROUTE(app, "/api/v1/devices/<string>/pair")
      .methods(crow::HTTPMethod::POST)([this](const std::string& bridgeId) {
        try {
          const auto result = hub_.pairHueBridge(bridgeId);
          if (!result.ok) {
            return errorResponse(409, result.error);
          }
          return jsonResponse(200, hub_.dashboard());
        } catch (const DiscoveryError& error) {
          return errorResponse(503, error.what());
        }
      });

  CROW_ROUTE(app, "/api/v1/rooms")
      .methods(crow::HTTPMethod::POST)(
          [this](const crow::request& request) { return saveRoomRequest(hub_, request); });

  CROW_ROUTE(app, "/api/v1/rooms/<string>")
      .methods(crow::HTTPMethod::PATCH)(
          [this](const crow::request& request, const std::string& id) {
            return saveRoomRequest(hub_, request, id);
          });

  CROW_ROUTE(app, "/api/v1/rooms/<string>")
      .methods(crow::HTTPMethod::DELETE)([this](const std::string& id) {
        return roomWriteResponse(hub_, hub_.removeRoom(id), 200);
      });

  CROW_ROUTE(app, "/api/v1/devices/<string>/room")
      .methods(crow::HTTPMethod::PUT)(
          [this](const crow::request& request, const std::string& deviceId) {
            const auto body = parseBody(request);
            if (!body || !body->contains("roomId")) {
              return errorResponse(400, "roomId is required");
            }
            const auto& value = body->at("roomId");
            if (value.is_null()) {
              return roomWriteResponse(hub_, hub_.assignDeviceRoom(deviceId, std::nullopt), 200);
            }
            if (!value.is_string()) {
              return errorResponse(400, "roomId must be a room ID or null");
            }
            const auto id = value.get<std::string>();
            if (id.empty() || id.size() > 36 || id.find('\0') != std::string::npos) {
              return errorResponse(400, "roomId must be a room ID or null");
            }
            return roomWriteResponse(hub_, hub_.assignDeviceRoom(deviceId, id), 200);
          });

  // Device registration (admin operation in the UML model).
  CROW_ROUTE(app, "/api/v1/devices")
      .methods(crow::HTTPMethod::POST)([this](const crow::request& request) {
        const std::optional<nlohmann::json> body = parseBody(request);
        if (!body) {
          return errorResponse(400, "malformed JSON body");
        }

        DeviceRecord record;
        record.id = body->value("id", std::string{});
        record.householdId = body->value("householdId", std::string{});
        record.name = body->value("name", std::string{});
        record.ipAddress = body->value("ipAddress", std::string{});
        record.deviceType = body->value("type", std::string{"generic"});
        record.status = body->value("status", std::string{"OFFLINE"});
        record.attributes = body->value("attributes", nlohmann::json::object());
        record.metadata = body->value("metadata", nlohmann::json::object());
        if (!record.metadata.is_object()) {
          return errorResponse(400, "metadata must be an object");
        }

        if (record.deviceType == "speaker" && record.metadata.contains("driver") &&
            record.metadata.at("driver") == "esphome") {
          if (record.name.empty() || record.name.size() > MAX_DEVICE_NAME_LENGTH ||
              record.ipAddress.empty() || record.ipAddress.size() > 45) {
            return errorResponse(400,
                                 "a speaker name (1-100 characters) and an IP address or host "
                                 "(1-45 characters) are required");
          }
          const auto result = hub_.registerEcho(record);
          if (!result.ok) {
            return errorResponse(409, result.error);
          }
          return jsonResponse(201, {{"registered", record.id}});
        }
        if (record.id.empty() || record.name.empty() || record.ipAddress.empty()) {
          return errorResponse(400, "id, name and ipAddress are required");
        }
        if (!hub_.devices().registerDevice(record)) {
          return errorResponse(409, "device " + record.id + " is already registered");
        }
        return jsonResponse(201, {{"registered", record.id}});
      });

  CROW_ROUTE(app, "/api/v1/devices/<string>")
  ([this](const std::string& deviceId) {
    const auto device = hub_.devices().state(deviceId);
    if (!device) {
      return errorResponse(404, "unknown device " + deviceId);
    }
    return jsonResponse(200, *device);
  });

  CROW_ROUTE(app, "/api/v1/devices/<string>")
      .methods(crow::HTTPMethod::PATCH)(
          [this, &app](const crow::request& request, const std::string& deviceId) {
            const std::optional<nlohmann::json> body = parseBody(request);
            if (!body || !body->contains("name") || !body->at("name").is_string()) {
              return errorResponse(400, "'name' must be a string");
            }
            const auto& user = app.get_context<AuthMiddleware>(request).user;
            switch (hub_.renameDevice(deviceId, body->at("name").get<std::string>(), user->id)) {
              case RenameResult::Renamed:
                break;
              case RenameResult::UnknownDevice:
                return errorResponse(404, "unknown device " + deviceId);
              case RenameResult::InvalidName:
                return errorResponse(400, "name must be 1-100 characters");
              case RenameResult::StorageFailed:
                return errorResponse(503, "could not save the new name");
            }
            return jsonResponse(200, hub_.devices().state(deviceId).value_or(nlohmann::json{}));
          });

  CROW_ROUTE(app, "/api/v1/devices/<string>")
      .methods(crow::HTTPMethod::DELETE)([this](const std::string& deviceId) {
        if (!hub_.removeDevice(deviceId)) {
          return errorResponse(404, "unknown device " + deviceId);
        }
        return crow::response(204);  // 204 carries no body
      });

  CROW_ROUTE(app, "/api/v1/devices/<string>/activity")
  ([this](const std::string& deviceId) {
    if (!hub_.devices().state(deviceId)) {
      return errorResponse(404, "unknown device " + deviceId);
    }
    const auto activity = hub_.deviceActivity(deviceId);
    if (!activity) {
      return errorResponse(503, "could not read device activity");
    }
    return jsonResponse(200, {{"events", *activity}});
  });

  CROW_ROUTE(app, "/api/v1/devices/<string>/timer")
      .methods(crow::HTTPMethod::POST)(
          [this, &app](const crow::request& request, const std::string& deviceId) {
            const auto body = parseBody(request);
            if (!body || !body->contains("durationSeconds") ||
                !body->at("durationSeconds").is_number_integer() ||
                body->at("durationSeconds") < 1 || body->at("durationSeconds") > 86400) {
              return errorResponse(400, "durationSeconds must be an integer from 1 to 86400");
            }
            const auto& user = app.get_context<AuthMiddleware>(request).user;
            return lightTimerResponse(
                hub_.createLightTimer(deviceId, user->id,
                                      body->at("durationSeconds").get<std::int64_t>()),
                true);
          });

  CROW_ROUTE(app, "/api/v1/devices/<string>/timer/<string>/cancel")
      .methods(crow::HTTPMethod::POST)([this, &app](const crow::request& request,
                                                    const std::string& deviceId,
                                                    const std::string& timerId) {
        const auto& user = app.get_context<AuthMiddleware>(request).user;
        return lightTimerResponse(
            hub_.cancelLightTimer(deviceId, timerId, user->id, user->role == "admin"), false);
      });

  // --- Device control -----------------------------------------------------
  CROW_ROUTE(app, "/api/v1/light-groups/off")
      .methods(crow::HTTPMethod::POST)([this, &app](const crow::request& request) {
        const auto body = parseBody(request);
        if (!body || body->size() != 1) {
          return errorResponse(400, "provide either roomId or floor");
        }
        const bool byFloor = body->contains("floor");
        const auto value = body->value(byFloor ? "floor" : "roomId", nlohmann::json(nullptr));
        const auto group = roomLabel(value);
        if (!group || group->empty() || (!byFloor && (group->size() > 36 || value != *group))) {
          return errorResponse(400, "provide a valid roomId or floor");
        }
        const auto& user = app.get_context<AuthMiddleware>(request).user;
        const auto results = hub_.turnOffLights(*group, byFloor, user->id);
        if (!results) {
          return errorResponse(503, "could not read the room layout");
        }
        return jsonResponse(200, {{"results", *results}});
      });

  CROW_ROUTE(app, "/api/v1/devices/<string>/commands")
      .methods(crow::HTTPMethod::POST)(
          [this, &app](const crow::request& request, const std::string& deviceId) {
            const std::optional<nlohmann::json> body = parseBody(request);
            if (!body) {
              return errorResponse(400, "malformed JSON body");
            }
            const std::string command = body->value("command", std::string{});
            if (command.empty()) {
              return errorResponse(400, "'command' is required");
            }
            const nlohmann::json params = body->value("params", nlohmann::json::object());

            const auto& user = app.get_context<AuthMiddleware>(request).user;
            const CommandResult result = hub_.sendCommand(deviceId, command, params, user->id);
            if (!result.ok) {
              const int code = result.error.starts_with("unknown device") ? 404 : 409;
              return errorResponse(code, result.error);
            }

            const auto device = hub_.devices().state(deviceId);
            const nlohmann::json state = device.value_or(nlohmann::json::object());
            return jsonResponse(200, state);
          });

  // --- Automation rules ---------------------------------------------------
  CROW_ROUTE(app, "/api/v1/rules")
  ([this] {
    nlohmann::json rules = nlohmann::json::array();
    for (const AutomationRule& rule : hub_.rules()) {
      rules.push_back(hub_.ruleJson(rule));
    }
    return jsonResponse(200, {{"rules", std::move(rules)}});
  });

  CROW_ROUTE(app, "/api/v1/rules")
      .methods(crow::HTTPMethod::POST)(
          [this](const crow::request& request) { return saveRuleRequest(hub_, request); });

  CROW_ROUTE(app, "/api/v1/rules/<string>")
      .methods(crow::HTTPMethod::PUT)(
          [this](const crow::request& request, const std::string& ruleId) {
            return saveRuleRequest(hub_, request, ruleId);
          });

  CROW_ROUTE(app, "/api/v1/rules/<string>")
      .methods(crow::HTTPMethod::DELETE)([this](const std::string& ruleId) {
        const auto result = hub_.removeRule(ruleId);
        if (result.status == RuleWriteStatus::NotFound) {
          return errorResponse(404, "unknown rule " + ruleId);
        }
        if (!result) {
          return errorResponse(503, "could not delete rule");
        }
        return crow::response{204};
      });

  CROW_ROUTE(app, "/api/v1/rules/<string>/enabled")
      .methods(crow::HTTPMethod::PUT)(
          [this](const crow::request& request, const std::string& ruleId) {
            const std::optional<nlohmann::json> body = parseBody(request);
            if (!body || !body->contains("enabled") || !body->at("enabled").is_boolean()) {
              return errorResponse(400, "'enabled' boolean is required");
            }
            const bool enabled = body->at("enabled").get<bool>();
            const auto result = hub_.setRuleEnabled(ruleId, enabled);
            if (result.status == RuleWriteStatus::NotFound) {
              return errorResponse(404, "unknown rule " + ruleId);
            }
            if (!result) {
              return errorResponse(503, "could not save rule");
            }
            return jsonResponse(200, {{"id", ruleId}, {"enabled", enabled}});
          });

  // Manual trigger: fires the rule's actions immediately.
  CROW_ROUTE(app, "/api/v1/rules/<string>/trigger")
      .methods(crow::HTTPMethod::POST)([this](const std::string& ruleId) {
        TriggerEvent event;
        event.kind = "manual";
        event.data["ruleId"] = ruleId;
        RuleRunReport report;
        const auto fired = hub_.handleEvent(event, &report);
        if (fired.empty()) {
          return errorResponse(404, "rule " + ruleId + " is unknown or disabled");
        }
        return jsonResponse(200, {{"fired", fired},
                                  {"actions", report.actions},
                                  {"truncated", report.truncated},
                                  {"pendingActions", report.pendingActions}});
      });

  // --- WebSocket ----------------------------------------------------------
  CROW_WEBSOCKET_ROUTE(app, "/api/v1/ws")
      .subprotocols({"homestr"})
      .onaccept([this](const crow::request& request, void** data) {
        const std::string token = requestToken(request);
        if (!auth_.validateSession(token)) {
          return false;
        }
        *data = new std::string(AuthService::tokenHash(token));
        return true;
      })
      .onopen([this](crow::websocket::connection& connection) {
        std::unique_ptr<std::string> hash{static_cast<std::string*>(connection.userdata())};
        connection.userdata(nullptr);
        if (!hash || !auth_.validateHash(*hash)) {
          connection.close("Session expired", 4001);
          return;
        }
        {
          const std::lock_guard<std::mutex> lock(clientsMutex_);
          clients_.emplace(&connection, *hash);
        }
        // Send the current state so a reconnecting client needs no extra fetch.
        connection.send_text(
            nlohmann::json{{"type", "snapshot"}, {"payload", hub_.dashboard()}}.dump());
      })
      .onclose([this](crow::websocket::connection& connection, const std::string&, uint16_t) {
        const std::lock_guard<std::mutex> lock(clientsMutex_);
        clients_.erase(&connection);
      })
      .onmessage([this](crow::websocket::connection& connection, const std::string& data, bool) {
        const std::lock_guard<std::mutex> lock(clientsMutex_);
        const auto found = clients_.find(&connection);
        if (found == clients_.end() || !auth_.validateHash(found->second)) {
          connection.close("Session expired", 4001);
          return;
        }
        // The WebSocket channel is push-only; "ping" keeps proxies from idling
        // the connection out.
        if (data == "ping") {
          connection.send_text(R"({"type":"pong"})");
        }
      });
}

}  // namespace homestr
