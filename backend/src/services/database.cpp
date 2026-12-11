#include "homestr/services/database.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "homestr/models/user.hpp"

#if HOMESTR_HAS_MARIADB
#include <mariadb/conncpp.hpp>
#endif

namespace homestr {
namespace {

constexpr std::size_t RECENT_RUN_LIMIT = 10;
// Newest audit entries returned per device; the WebUI scrolls through them.
constexpr std::size_t DEVICE_ACTIVITY_LIMIT = 100;

// MariaDB's `uq_users_email` index compares ignoring case; the in-memory fake matches it.
bool emailsEqual(const std::string& left, const std::string& right) {
  return std::equal(
      left.begin(), left.end(), right.begin(), right.end(),
      [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
}

std::string envOr(const char* key, std::string fallback) {
  const char* value = std::getenv(key);
  return (value != nullptr && *value != '\0') ? std::string{value} : std::move(fallback);
}

}  // namespace

std::string DatabaseConfig::connectionUrl() const {
  return "jdbc:mariadb://" + host + ":" + std::to_string(port) + "/" + schema;
}

DatabaseConfig DatabaseConfig::fromEnvironment() {
  DatabaseConfig config;
  config.host = envOr("DB_HOST", config.host);
  config.port = std::atoi(envOr("DB_PORT", "3306").c_str());
  config.schema = envOr("MARIADB_DATABASE", config.schema);
  config.user = envOr("MARIADB_USER", config.user);
  config.password = envOr("MARIADB_PASSWORD", config.password);
  return config;
}

User UserRecord::toUser() const {
  return User{id, name, email, passwordHash, parseRole(role)};
}

AutomationRule RuleRecord::toRule() const {
  AutomationRule rule{id, name, parseTriggerType(triggerType), triggerPayload, condition};
  rule.setLastFiredAt(lastFiredAt);
  for (const auto& action : actions) {
    rule.addAction(action);
  }
  if (!enabled) {
    rule.disable();
  }
  return rule;
}

RuleRecord RuleRecord::fromRule(const AutomationRule& rule, const std::string& householdId) {
  return {rule.id(),
          householdId,
          rule.name(),
          rule.enabled(),
          std::string{toString(rule.triggerType())},
          rule.triggerPayload(),
          rule.actions(),
          rule.lastFiredAt(),
          rule.condition()};
}

nlohmann::json RoomRecord::toJson() const {
  return {{"id", id},
          {"name", name},
          {"floor", floor ? nlohmann::json(*floor) : nlohmann::json(nullptr)},
          {"deviceIds", deviceIds}};
}

nlohmann::json LightTimerRecord::toJson() const {
  return {{"id", id},
          {"deviceId", deviceId},
          {"creatorId", creatorId},
          {"deadline", deadline},
          {"status", status}};
}

// ---------------------------------------------------------------------------
// InMemoryDatabase
// ---------------------------------------------------------------------------

bool InMemoryDatabase::connect() {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  connected_ = true;
  return true;
}

bool InMemoryDatabase::isConnected() const {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  return connected_;
}

void InMemoryDatabase::addUser(UserRecord record) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  users_.push_back(std::move(record));
}

std::optional<UserRecord> InMemoryDatabase::findUserByEmail(const std::string& email) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto match = std::find_if(users_.begin(), users_.end(),
                                  [&email](const UserRecord& user) { return user.email == email; });
  if (match == users_.end()) {
    return std::nullopt;
  }
  return *match;
}

UserWriteStatus InMemoryDatabase::createUser(const UserRecord& user, const std::string&) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  // MariaDB's unique index is case-insensitive; match it.
  const auto taken = std::any_of(users_.begin(), users_.end(), [&user](const UserRecord& other) {
    return emailsEqual(other.email, user.email);
  });
  if (taken) {
    return UserWriteStatus::EmailTaken;
  }
  users_.push_back(user);
  return UserWriteStatus::Saved;
}

UserWriteStatus InMemoryDatabase::updateUser(const UserRecord& user, bool revokeSessions) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto match = std::find_if(users_.begin(), users_.end(),
                                  [&user](const UserRecord& other) { return other.id == user.id; });
  if (match == users_.end()) {
    return UserWriteStatus::NotFound;
  }
  if (std::any_of(users_.begin(), users_.end(), [&](const UserRecord& other) {
        return other.id != user.id && emailsEqual(other.email, user.email);
      })) {
    return UserWriteStatus::EmailTaken;
  }
  match->name = user.name;
  match->email = user.email;
  match->passwordHash = user.passwordHash;
  if (revokeSessions) {
    std::erase_if(sessions_, [&user](const auto& session) { return session.userId == user.id; });
  }
  return UserWriteStatus::Saved;
}

UserWriteStatus InMemoryDatabase::deleteUser(const std::string& userId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (std::erase_if(users_, [&userId](const UserRecord& user) { return user.id == userId; }) == 0) {
    return UserWriteStatus::NotFound;
  }
  std::erase_if(sessions_, [&userId](const auto& session) { return session.userId == userId; });
  return UserWriteStatus::Saved;
}

bool InMemoryDatabase::updatePasswordHash(const std::string& email, const std::string& hash) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& user : users_) {
    if (user.email == email) {
      user.passwordHash = hash;
      std::erase_if(sessions_, [&user](const auto& session) { return session.userId == user.id; });
      return true;
    }
  }
  return false;
}

bool InMemoryDatabase::saveSession(const SessionRecord& session, const std::string& verifiedHash) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const bool current = std::any_of(users_.begin(), users_.end(), [&](const auto& user) {
    return user.id == session.userId && user.passwordHash == verifiedHash;
  });
  if (!current) {
    return false;
  }
  sessions_.push_back(session);
  return true;
}

std::optional<UserRecord> InMemoryDatabase::findSessionUser(const std::string& tokenHash,
                                                            std::int64_t now) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (const auto& session : sessions_) {
    if (session.tokenHash == tokenHash && session.expiresAt > now) {
      for (const auto& user : users_) {
        if (user.id == session.userId) {
          return user;
        }
      }
    }
  }
  return std::nullopt;
}

bool InMemoryDatabase::deleteSession(const std::string& tokenHash) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::erase_if(sessions_,
                [&tokenHash](const auto& session) { return session.tokenHash == tokenHash; });
  return true;
}

std::optional<std::vector<RuleRecord>> InMemoryDatabase::listRules(const std::string& householdId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::vector<RuleRecord> records;
  for (const auto& record : rules_) {
    if (record.householdId == householdId) {
      records.push_back(record);
    }
  }
  std::sort(records.begin(), records.end(),
            [](const auto& left, const auto& right) { return left.id < right.id; });
  return records;
}

bool InMemoryDatabase::saveRule(const RuleRecord& record) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto match = std::find_if(rules_.begin(), rules_.end(),
                                  [&](const auto& existing) { return existing.id == record.id; });
  if (match == rules_.end()) {
    rules_.push_back(record);
  } else if (match->householdId == record.householdId) {
    const auto lastFiredAt = match->lastFiredAt;
    *match = record;
    match->lastFiredAt = lastFiredAt;
  } else {
    return false;
  }
  return true;
}

bool InMemoryDatabase::claimScheduledRun(const std::string& householdId, const std::string& ruleId,
                                         std::int64_t minute) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& rule : rules_) {
    if (rule.householdId == householdId && rule.id == ruleId && rule.enabled &&
        rule.triggerType == "SCHEDULE" && (!rule.lastFiredAt || *rule.lastFiredAt < minute)) {
      rule.lastFiredAt = minute;
      return true;
    }
  }
  return false;
}

bool InMemoryDatabase::deleteRule(const std::string& householdId, const std::string& ruleId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::erase_if(ruleRuns_, [&](const auto& entry) {
    return entry.householdId == householdId && entry.run.at("ruleId") == ruleId;
  });
  return std::erase_if(rules_, [&](const auto& rule) {
           return rule.id == ruleId && rule.householdId == householdId;
         }) > 0;
}

std::int64_t InMemoryDatabase::startRuleRun(const std::string& householdId,
                                            const AutomationRule& rule, std::int64_t startedAt,
                                            std::int64_t parentRunId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (std::none_of(rules_.begin(), rules_.end(), [&](const auto& entry) {
        return entry.householdId == householdId && entry.id == rule.id();
      })) {
    return 0;
  }
  const auto id = nextRunId_++;
  ruleRuns_.push_back(
      {householdId,
       {{"id", std::to_string(id)},
        {"ruleId", rule.id()},
        {"triggerType", toString(rule.triggerType())},
        {"trigger", rule.triggerPayload()},
        {"startedAt", startedAt},
        {"status", "RUNNING"},
        {"skipReason", nullptr},
        {"parentRunId",
         parentRunId == 0 ? nlohmann::json(nullptr) : nlohmann::json(std::to_string(parentRunId))},
        {"actions", nlohmann::json::array()}}});
  return id;
}

void InMemoryDatabase::finishRuleRun(const std::string& householdId, std::int64_t runId,
                                     const std::string& status, const nlohmann::json& actions,
                                     const std::string& skipReason) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto id = std::to_string(runId);
  for (auto& entry : ruleRuns_) {
    if (entry.householdId == householdId && entry.run.at("id") == id &&
        entry.run.at("status") == "RUNNING") {
      entry.run["status"] = status;
      entry.run["actions"] = actions;
      if (!skipReason.empty()) {
        entry.run["skipReason"] = skipReason;
      }
      return;
    }
  }
}

void InMemoryDatabase::interruptRuleRuns(const std::string& householdId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& entry : ruleRuns_) {
    if (entry.householdId == householdId && entry.run.at("status") == "RUNNING") {
      entry.run["status"] = "INCOMPLETE";
    }
  }
}

nlohmann::json InMemoryDatabase::listRuleRuns(const std::string& householdId,
                                              const std::string& ruleId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto history = nlohmann::json::array();
  for (auto it = ruleRuns_.rbegin(); it != ruleRuns_.rend() && history.size() < RECENT_RUN_LIMIT;
       ++it) {
    if (it->householdId == householdId && it->run.at("ruleId") == ruleId) {
      history.push_back(it->run);
    }
  }
  return history;
}

std::optional<bool> InMemoryDatabase::createLightTimer(const LightTimerRecord& timer) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& existing : lightTimers_) {
    if (existing.deviceId == timer.deviceId) {
      if (existing.status == "PENDING" || existing.status == "CLAIMED") {
        return false;
      }
      existing = timer;
      return true;
    }
  }
  lightTimers_.push_back(timer);
  return true;
}

std::optional<bool> InMemoryDatabase::transitionLightTimer(const std::string& householdId,
                                                           const std::string& id,
                                                           const std::string& from,
                                                           const std::string& to) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& timer : lightTimers_) {
    if (timer.householdId == householdId && timer.id == id && timer.status == from) {
      timer.status = to;
      return true;
    }
  }
  return false;
}

std::optional<std::vector<LightTimerRecord>> InMemoryDatabase::listLightTimers(
    const std::string& householdId, std::optional<std::int64_t> dueAt) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::vector<LightTimerRecord> timers;
  for (const auto& timer : lightTimers_) {
    if (timer.householdId == householdId &&
        (!dueAt || (timer.status == "PENDING" && timer.deadline <= *dueAt))) {
      timers.push_back(timer);
    }
  }
  return timers;
}

bool InMemoryDatabase::recoverLightTimers(const std::string& householdId, std::int64_t now) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& timer : lightTimers_) {
    if (timer.householdId != householdId) {
      continue;
    }
    if (timer.status == "CLAIMED") {
      timer.status = "UNKNOWN";
    } else if (timer.status == "PENDING" && timer.deadline <= now) {
      timer.status = "MISSED";
    }
  }
  return true;
}

nlohmann::json InMemoryDatabase::listRooms(const std::string& householdId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto rooms = nlohmann::json::array();
  for (auto room : rooms_) {
    if (room.householdId != householdId) {
      continue;
    }
    for (const auto& device : devices_) {
      if (device.householdId == householdId && device.roomId == room.id) {
        room.deviceIds.push_back(device.id);
      }
    }
    rooms.push_back(room.toJson());
  }
  return rooms;
}

std::optional<bool> InMemoryDatabase::saveRoom(const RoomRecord& room, bool creating) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto match = std::find_if(rooms_.begin(), rooms_.end(),
                                  [&](const auto& entry) { return entry.id == room.id; });
  if (creating) {
    if (match != rooms_.end()) {
      return std::nullopt;
    }
    rooms_.push_back(room);
  } else {
    if (match == rooms_.end() || match->householdId != room.householdId) {
      return false;
    }
    *match = room;
  }
  return true;
}

std::optional<bool> InMemoryDatabase::deleteRoom(const std::string& householdId,
                                                 const std::string& id) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (!std::erase_if(rooms_, [&](const auto& room) {
        return room.householdId == householdId && room.id == id;
      })) {
    return false;
  }
  for (auto& device : devices_) {
    if (device.roomId == id) {
      device.roomId.reset();
    }
  }
  return true;
}

std::optional<bool> InMemoryDatabase::assignDeviceRoom(const std::string& householdId,
                                                       const std::string& deviceId,
                                                       const std::optional<std::string>& roomId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto device = std::find_if(devices_.begin(), devices_.end(), [&](const auto& entry) {
    return entry.householdId == householdId && entry.id == deviceId;
  });
  if (device == devices_.end() ||
      (roomId && std::none_of(rooms_.begin(), rooms_.end(), [&](const auto& room) {
         return room.householdId == householdId && room.id == *roomId;
       }))) {
    return false;
  }
  device->roomId = roomId;
  return true;
}

std::vector<DeviceRecord> InMemoryDatabase::listDevices(const std::string& householdId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::vector<DeviceRecord> result;
  for (const DeviceRecord& device : devices_) {
    if (householdId.empty() || device.householdId == householdId) {
      result.push_back(device);
    }
  }
  return result;
}

std::optional<DeviceRecord> InMemoryDatabase::findDevice(const std::string& deviceId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto match =
      std::find_if(devices_.begin(), devices_.end(),
                   [&deviceId](const DeviceRecord& device) { return device.id == deviceId; });
  if (match == devices_.end()) {
    return std::nullopt;
  }
  return *match;
}

bool InMemoryDatabase::saveDevice(const DeviceRecord& record) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto match =
      std::find_if(devices_.begin(), devices_.end(),
                   [&record](const DeviceRecord& device) { return device.id == record.id; });
  if (match == devices_.end()) {
    devices_.push_back(record);
    devices_.back().roomId.reset();
  } else {
    const auto roomId = match->householdId == record.householdId ? match->roomId : std::nullopt;
    *match = record;
    match->roomId = roomId;
  }
  return true;
}

bool InMemoryDatabase::saveDevices(const std::vector<DeviceRecord>& records) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto previous = devices_;
  for (const auto& record : records) {
    if (!saveDevice(record)) {
      devices_ = std::move(previous);
      return false;
    }
  }
  return true;
}

bool InMemoryDatabase::deleteDevice(const std::string& deviceId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto removed =
      std::remove_if(devices_.begin(), devices_.end(),
                     [&deviceId](const DeviceRecord& device) { return device.id == deviceId; });
  if (removed == devices_.end()) {
    return false;
  }
  devices_.erase(removed, devices_.end());
  std::erase_if(events_, [&](const auto& event) { return event.at("deviceId") == deviceId; });
  std::erase_if(lightTimers_, [&](const auto& timer) { return timer.deviceId == deviceId; });
  // Mirror the schema's ON DELETE CASCADE on automation_actions.device_id.
  for (RuleRecord& rule : rules_) {
    std::erase_if(rule.actions,
                  [&deviceId](const RuleAction& action) { return action.deviceId == deviceId; });
  }
  return true;
}

std::optional<nlohmann::json> InMemoryDatabase::listDeviceActivity(const std::string& householdId,
                                                                   const std::string& deviceId) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto activity = nlohmann::json::array();
  const auto device = findDevice(deviceId);
  if (!device || device->householdId != householdId) {
    return activity;
  }
  for (auto it = events_.rbegin(); it != events_.rend() && activity.size() < DEVICE_ACTIVITY_LIMIT;
       ++it) {
    const auto& event = *it;
    if (event.at("deviceId") != deviceId) {
      continue;
    }
    const auto actorId = event.at("actorId").get<std::string>();
    const auto& actorType = event.at("actorType");
    nlohmann::json actorName = nullptr;
    if (actorType == "USER") {
      const auto user = std::find_if(users_.begin(), users_.end(),
                                     [&](const auto& entry) { return entry.id == actorId; });
      if (user != users_.end()) {
        actorName = user->name;
      }
    } else if (actorType == "RULE") {
      const auto rule = std::find_if(rules_.begin(), rules_.end(), [&](const auto& entry) {
        return entry.id == actorId && entry.householdId == householdId;
      });
      if (rule != rules_.end()) {
        actorName = rule->name;
      }
    }
    activity.push_back({{"id", std::to_string(it.base() - events_.begin())},
                        {"occurredAt", event.at("occurredAt")},
                        {"actorType", actorType},
                        {"actorName", actorName},
                        {"command", event.at("command")},
                        {"succeeded", event.at("succeeded")}});
  }
  return activity;
}

bool InMemoryDatabase::recordEvent(const std::string& deviceId, const std::string& actorType,
                                   const std::string& actorId, const std::string& command,
                                   const nlohmann::json& payload, bool succeeded) {
  const std::lock_guard<std::recursive_mutex> lock(mutex_);
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  events_.push_back({{"deviceId", deviceId},
                     {"occurredAt", std::chrono::duration_cast<std::chrono::seconds>(now).count()},
                     {"actorType", actorType},
                     {"actorId", actorId},
                     {"command", command},
                     {"payload", payload},
                     {"succeeded", succeeded}});
  return true;
}

#if HOMESTR_HAS_MARIADB
// ---------------------------------------------------------------------------
// MariaDbDatabase -- MariaDB Connector/C++ implementation.
// ---------------------------------------------------------------------------
namespace {

class MariaDbDatabase : public Database {
 public:
  explicit MariaDbDatabase(DatabaseConfig config) : config_(std::move(config)) {}

  bool connect() override {
    const std::lock_guard<std::recursive_mutex> lock(mutex_);
    try {
      connection_ = open();
      return connection_ != nullptr;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] connect failed: " << error.what() << '\n';
      connection_.reset();
      return false;
    }
  }

  bool isConnected() const override {
    const std::lock_guard<std::recursive_mutex> lock(mutex_);
    return isAlive();
  }

  std::optional<UserRecord> findUserByEmail(const std::string& email) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT id, name, email, password_hash, role FROM users WHERE "
          "email = ?"));
      statement->setString(1, email);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      if (!rows->next()) {
        return std::nullopt;
      }
      UserRecord record;
      record.id = rows->getString("id").c_str();
      record.name = rows->getString("name").c_str();
      record.email = rows->getString("email").c_str();
      record.passwordHash = rows->getString("password_hash").c_str();
      record.role = rows->getString("role").c_str();
      return record;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] findUserByEmail: " << error.what() << '\n';
      return std::nullopt;
    }
  }

  UserWriteStatus createUser(const UserRecord& user, const std::string& householdId) override {
    constexpr int DUPLICATE_ENTRY = 1062;  // ER_DUP_ENTRY: uq_users_email
    const auto lock = acquire();
    try {
      connection_->setAutoCommit(false);
      std::unique_ptr<sql::PreparedStatement> insert(connection_->prepareStatement(
          "INSERT INTO users (id, name, email, password_hash, role) VALUES (?, ?, ?, ?, ?)"));
      insert->setString(1, user.id);
      insert->setString(2, user.name);
      insert->setString(3, user.email);
      insert->setString(4, user.passwordHash);
      insert->setString(5, user.role);
      insert->executeUpdate();
      std::unique_ptr<sql::PreparedStatement> join(connection_->prepareStatement(
          "INSERT INTO household_members (household_id, user_id, member_role) "
          "VALUES (?, ?, 'member')"));
      join->setString(1, householdId);
      join->setString(2, user.id);
      join->executeUpdate();
      connection_->commit();
      connection_->setAutoCommit(true);
      return UserWriteStatus::Saved;
    } catch (sql::SQLException& error) {  // getErrorCode() is not const
      try {
        connection_->rollback();
        connection_->setAutoCommit(true);
      } catch (const sql::SQLException&) {
      }
      if (error.getErrorCode() == DUPLICATE_ENTRY) {
        return UserWriteStatus::EmailTaken;
      }
      std::cerr << "[db] account creation failed\n";
      return UserWriteStatus::StorageError;
    }
  }

  UserWriteStatus updateUser(const UserRecord& user, bool revokeSessions) override {
    constexpr int DUPLICATE_ENTRY = 1062;  // ER_DUP_ENTRY: uq_users_email
    const auto lock = acquire();
    try {
      connection_->setAutoCommit(false);
      // MariaDB reports 0 affected rows for an unchanged row, so look the user up first.
      std::unique_ptr<sql::PreparedStatement> find(
          connection_->prepareStatement("SELECT id FROM users WHERE id = ? FOR UPDATE"));
      find->setString(1, user.id);
      std::unique_ptr<sql::ResultSet> rows(find->executeQuery());
      if (!rows->next()) {
        connection_->rollback();
        connection_->setAutoCommit(true);
        return UserWriteStatus::NotFound;
      }
      std::unique_ptr<sql::PreparedStatement> update(connection_->prepareStatement(
          "UPDATE users SET name = ?, email = ?, password_hash = ? WHERE id = ?"));
      update->setString(1, user.name);
      update->setString(2, user.email);
      update->setString(3, user.passwordHash);
      update->setString(4, user.id);
      update->executeUpdate();
      if (revokeSessions) {
        std::unique_ptr<sql::PreparedStatement> revoke(
            connection_->prepareStatement("DELETE FROM sessions WHERE user_id = ?"));
        revoke->setString(1, user.id);
        revoke->executeUpdate();
      }
      connection_->commit();
      connection_->setAutoCommit(true);
      return UserWriteStatus::Saved;
    } catch (sql::SQLException& error) {  // getErrorCode() is not const
      try {
        connection_->rollback();
        connection_->setAutoCommit(true);
      } catch (const sql::SQLException&) {
      }
      if (error.getErrorCode() == DUPLICATE_ENTRY) {
        return UserWriteStatus::EmailTaken;
      }
      std::cerr << "[db] account update failed\n";
      return UserWriteStatus::StorageError;
    }
  }

  UserWriteStatus deleteUser(const std::string& userId) override {
    const auto lock = acquire();
    try {
      // sessions and household_members cascade; rules.owner_user_id becomes NULL.
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement("DELETE FROM users WHERE id = ?"));
      statement->setString(1, userId);
      return statement->executeUpdate() > 0 ? UserWriteStatus::Saved : UserWriteStatus::NotFound;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] account deletion failed\n";
      return UserWriteStatus::StorageError;
    }
  }

  bool updatePasswordHash(const std::string& email, const std::string& hash) override {
    const auto lock = acquire();
    try {
      connection_->setAutoCommit(false);
      std::unique_ptr<sql::PreparedStatement> update(
          connection_->prepareStatement("UPDATE users SET password_hash = ? WHERE email = ?"));
      update->setString(1, hash);
      update->setString(2, email);
      const bool changed = update->executeUpdate() > 0;
      std::unique_ptr<sql::PreparedStatement> revoke(connection_->prepareStatement(
          "DELETE FROM sessions WHERE user_id IN (SELECT id FROM users WHERE email = ?)"));
      revoke->setString(1, email);
      revoke->executeUpdate();
      connection_->commit();
      connection_->setAutoCommit(true);
      return changed;
    } catch (const sql::SQLException&) {
      try {
        connection_->rollback();
        connection_->setAutoCommit(true);
      } catch (const sql::SQLException&) {
      }
      std::cerr << "[db] password update failed\n";
      return false;
    }
  }

  bool saveSession(const SessionRecord& session, const std::string& verifiedHash) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement("INSERT INTO sessions (token_hash, user_id, expires_at) "
                                        "SELECT ?, id, FROM_UNIXTIME(?) FROM users WHERE id = ? "
                                        "AND BINARY password_hash = BINARY ?"));
      statement->setString(1, session.tokenHash);
      statement->setInt64(2, session.expiresAt);
      statement->setString(3, session.userId);
      statement->setString(4, verifiedHash);
      return statement->executeUpdate() == 1;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] session write failed\n";
      return false;
    }
  }

  std::optional<UserRecord> findSessionUser(const std::string& tokenHash,
                                            std::int64_t now) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT u.id, u.name, u.email, u.password_hash, u.role FROM users u "
          "JOIN sessions s ON s.user_id = u.id WHERE s.token_hash = ? AND s.expires_at > "
          "FROM_UNIXTIME(?)"));
      statement->setString(1, tokenHash);
      statement->setInt64(2, now);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      if (!rows->next()) {
        return std::nullopt;
      }
      return UserRecord{rows->getString("id").c_str(), rows->getString("name").c_str(),
                        rows->getString("email").c_str(), rows->getString("password_hash").c_str(),
                        rows->getString("role").c_str()};
    } catch (const sql::SQLException&) {
      std::cerr << "[db] session lookup failed\n";
      return std::nullopt;
    }
  }

  bool deleteSession(const std::string& tokenHash) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement("DELETE FROM sessions WHERE token_hash = ?"));
      statement->setString(1, tokenHash);
      statement->executeUpdate();
      return true;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] session deletion failed\n";
      return false;
    }
  }

  std::optional<std::vector<RuleRecord>> listRules(const std::string& householdId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT r.id, r.household_id, r.name, r.enabled, r.trigger_type, r.trigger_payload, "
          "UNIX_TIMESTAMP(r.last_fired_at) AS last_fired_at, r.condition_payload, "
          "a.id AS action_id, a.device_id, a.command, a.command_params, a.delay_seconds "
          "FROM automation_rules r LEFT JOIN automation_actions a ON a.rule_id = r.id "
          "WHERE r.household_id = ? ORDER BY r.id, a.sequence_no"));
      statement->setString(1, householdId);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      std::vector<RuleRecord> records;
      while (rows->next()) {
        const std::string id = rows->getString("id").c_str();
        if (records.empty() || records.back().id != id) {
          RuleRecord record;
          record.id = id;
          record.householdId = rows->getString("household_id").c_str();
          record.name = rows->getString("name").c_str();
          record.enabled = rows->getBoolean("enabled");
          if (!rows->isNull("last_fired_at")) {
            record.lastFiredAt = rows->getInt64("last_fired_at");
          }
          record.triggerType = rows->getString("trigger_type").c_str();
          record.triggerPayload = nlohmann::json::parse(rows->getString("trigger_payload").c_str());
          if (!rows->isNull("condition_payload")) {
            record.condition = nlohmann::json::parse(rows->getString("condition_payload").c_str());
          }
          records.push_back(std::move(record));
        }
        if (!rows->isNull("action_id")) {
          records.back().actions.push_back(
              {rows->getString("device_id").c_str(), rows->getString("command").c_str(),
               rows->isNull("command_params")
                   ? nlohmann::json::object()
                   : nlohmann::json::parse(rows->getString("command_params").c_str()),
               rows->getInt("delay_seconds")});
        }
      }
      return records;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] rule read failed\n";
    } catch (const nlohmann::json::exception&) {
      std::cerr << "[db] invalid rule JSON\n";
    }
    return std::nullopt;
  }

  bool saveRule(const RuleRecord& record) override {
    const auto lock = acquire();
    try {
      connection_->setAutoCommit(false);
      {
        std::unique_ptr<sql::PreparedStatement> check(connection_->prepareStatement(
            "SELECT household_id FROM automation_rules WHERE id = ? FOR UPDATE"));
        check->setString(1, record.id);
        std::unique_ptr<sql::ResultSet> rows(check->executeQuery());
        if (rows->next() &&
            std::string{rows->getString("household_id").c_str()} != record.householdId) {
          connection_->rollback();
          connection_->setAutoCommit(true);
          return false;
        }
      }
      std::unique_ptr<sql::PreparedStatement> rule(connection_->prepareStatement(
          "INSERT INTO automation_rules (id, household_id, name, enabled, trigger_type, "
          "trigger_payload, condition_payload) "
          "VALUES (?, ?, ?, ?, ?, ?, NULLIF(?, 'null')) ON DUPLICATE KEY UPDATE name = "
          "VALUES(name), "
          "enabled = VALUES(enabled), trigger_type = VALUES(trigger_type), "
          "trigger_payload = VALUES(trigger_payload), condition_payload = "
          "VALUES(condition_payload)"));
      rule->setString(1, record.id);
      rule->setString(2, record.householdId);
      rule->setString(3, record.name);
      rule->setBoolean(4, record.enabled);
      rule->setString(5, record.triggerType);
      rule->setString(6, record.triggerPayload.dump());
      rule->setString(7, record.condition.dump());
      rule->executeUpdate();
      std::unique_ptr<sql::PreparedStatement> clear(
          connection_->prepareStatement("DELETE FROM automation_actions WHERE rule_id = ?"));
      clear->setString(1, record.id);
      clear->executeUpdate();
      std::unique_ptr<sql::PreparedStatement> action(
          connection_->prepareStatement("INSERT INTO automation_actions (rule_id, device_id, "
                                        "sequence_no, command, command_params, delay_seconds) "
                                        "VALUES (?, ?, ?, ?, ?, ?)"));
      for (std::size_t index = 0; index < record.actions.size(); ++index) {
        const auto& entry = record.actions[index];
        action->setString(1, record.id);
        action->setString(2, entry.deviceId);
        action->setUInt64(3, index);
        action->setString(4, entry.command);
        action->setString(5, entry.params.dump());
        action->setInt(6, entry.delaySeconds);
        action->executeUpdate();
      }
      connection_->commit();
      connection_->setAutoCommit(true);
      return true;
    } catch (const sql::SQLException&) {
      try {
        connection_->rollback();
        connection_->setAutoCommit(true);
      } catch (const sql::SQLException&) {
      }
      std::cerr << "[db] rule write failed\n";
      return false;
    }
  }

  bool claimScheduledRun(const std::string& householdId, const std::string& ruleId,
                         std::int64_t minute) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "UPDATE automation_rules SET last_fired_at = FROM_UNIXTIME(?) "
          "WHERE id = ? AND household_id = ? AND enabled = TRUE AND trigger_type = 'SCHEDULE' "
          "AND (last_fired_at IS NULL OR last_fired_at < FROM_UNIXTIME(?))"));
      statement->setInt64(1, minute);
      statement->setString(2, ruleId);
      statement->setString(3, householdId);
      statement->setInt64(4, minute);
      return statement->executeUpdate() == 1;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] scheduled run claim failed\n";
      return false;
    }
  }

  std::optional<bool> createLightTimer(const LightTimerRecord& timer) override {
    const auto lock = acquire();
    try {
      // Change status last so all preceding assignments see the prior status.
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "INSERT INTO light_timers (id, household_id, device_id, creator_id, deadline) "
          "VALUES (?, ?, ?, ?, ?) ON DUPLICATE KEY UPDATE "
          "id = IF(status IN ('PENDING', 'CLAIMED'), id, VALUES(id)), "
          "creator_id = IF(status IN ('PENDING', 'CLAIMED'), creator_id, VALUES(creator_id)), "
          "deadline = IF(status IN ('PENDING', 'CLAIMED'), deadline, VALUES(deadline)), "
          "status = IF(status IN ('PENDING', 'CLAIMED'), status, 'PENDING') RETURNING id"));
      statement->setString(1, timer.id);
      statement->setString(2, timer.householdId);
      statement->setString(3, timer.deviceId);
      statement->setString(4, timer.creatorId);
      statement->setInt64(5, timer.deadline);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      return rows->next() && rows->getString("id").c_str() == timer.id;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] light timer creation failed\n";
      return std::nullopt;
    }
  }

  std::optional<bool> transitionLightTimer(const std::string& householdId, const std::string& id,
                                           const std::string& from,
                                           const std::string& to) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "UPDATE light_timers SET status = ? WHERE household_id = ? AND id = ? AND status = ?"));
      statement->setString(1, to);
      statement->setString(2, householdId);
      statement->setString(3, id);
      statement->setString(4, from);
      return statement->executeUpdate() == 1;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] light timer status update failed\n";
      return std::nullopt;
    }
  }

  std::optional<std::vector<LightTimerRecord>> listLightTimers(
      const std::string& householdId, std::optional<std::int64_t> dueAt) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT id, device_id, creator_id, deadline, status FROM light_timers "
          "WHERE household_id = ? AND (? OR (status = 'PENDING' AND deadline <= ?))"));
      statement->setString(1, householdId);
      statement->setBoolean(2, !dueAt);
      statement->setInt64(3, dueAt.value_or(0));
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      std::vector<LightTimerRecord> timers;
      while (rows->next()) {
        timers.push_back({rows->getString("id").c_str(), householdId,
                          rows->getString("device_id").c_str(),
                          rows->getString("creator_id").c_str(), rows->getInt64("deadline"),
                          rows->getString("status").c_str()});
      }
      return timers;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] light timer read failed\n";
      return std::nullopt;
    }
  }

  bool recoverLightTimers(const std::string& householdId, std::int64_t now) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "UPDATE light_timers SET status = IF(status = 'CLAIMED', 'UNKNOWN', 'MISSED') "
          "WHERE household_id = ? AND (status = 'CLAIMED' OR "
          "(status = 'PENDING' AND deadline <= ?))"));
      statement->setString(1, householdId);
      statement->setInt64(2, now);
      statement->executeUpdate();
      return true;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] light timer recovery failed\n";
      return false;
    }
  }

  bool deleteRule(const std::string& householdId, const std::string& ruleId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "DELETE FROM automation_rules WHERE id = ? AND household_id = ?"));
      statement->setString(1, ruleId);
      statement->setString(2, householdId);
      return statement->executeUpdate() > 0;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] rule deletion failed\n";
      return false;
    }
  }

  std::int64_t startRuleRun(const std::string& householdId, const AutomationRule& rule,
                            std::int64_t startedAt, std::int64_t parentRunId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "INSERT INTO automation_runs (household_id, rule_id, parent_run_id, trigger_type, "
          "trigger_payload, started_at, status, actions) "
          "SELECT household_id, id, NULLIF(?, 0), ?, ?, ?, 'RUNNING', '[]' "
          "FROM automation_rules WHERE household_id = ? AND id = ? RETURNING id"));
      statement->setInt64(1, parentRunId);
      statement->setString(2, std::string(toString(rule.triggerType())));
      statement->setString(3, rule.triggerPayload().dump());
      statement->setInt64(4, startedAt);
      statement->setString(5, householdId);
      statement->setString(6, rule.id());
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      return rows->next() ? rows->getInt64("id") : 0;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] startRuleRun: " << error.what() << '\n';
      return 0;
    }
  }

  void finishRuleRun(const std::string& householdId, std::int64_t runId, const std::string& status,
                     const nlohmann::json& actions, const std::string& skipReason) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "UPDATE automation_runs SET status = ?, actions = ?, skip_reason = NULLIF(?, '') "
          "WHERE household_id = ? AND id = ? AND status = 'RUNNING'"));
      statement->setString(1, status);
      statement->setString(2, actions.dump());
      statement->setString(3, skipReason);
      statement->setString(4, householdId);
      statement->setInt64(5, runId);
      statement->executeUpdate();
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] finishRuleRun: " << error.what() << '\n';
    }
  }

  void interruptRuleRuns(const std::string& householdId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement("UPDATE automation_runs SET status = 'INCOMPLETE' "
                                        "WHERE household_id = ? AND status = 'RUNNING'"));
      statement->setString(1, householdId);
      statement->executeUpdate();
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] interruptRuleRuns: " << error.what() << '\n';
    }
  }

  nlohmann::json listRuleRuns(const std::string& householdId, const std::string& ruleId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT id, parent_run_id, trigger_type, trigger_payload, started_at, status, actions, "
          "skip_reason "
          "FROM automation_runs WHERE household_id = ? AND rule_id = ? ORDER BY id DESC LIMIT ?"));
      statement->setString(1, householdId);
      statement->setString(2, ruleId);
      statement->setInt(3, static_cast<int>(RECENT_RUN_LIMIT));
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      auto history = nlohmann::json::array();
      while (rows->next()) {
        history.push_back(
            {{"id", std::to_string(rows->getInt64("id"))},
             {"ruleId", ruleId},
             {"triggerType", rows->getString("trigger_type").c_str()},
             {"trigger", nlohmann::json::parse(rows->getString("trigger_payload").c_str())},
             {"startedAt", rows->getInt64("started_at")},
             {"status", rows->getString("status").c_str()},
             {"skipReason", rows->isNull("skip_reason")
                                ? nlohmann::json(nullptr)
                                : nlohmann::json(rows->getString("skip_reason").c_str())},
             {"parentRunId", rows->isNull("parent_run_id")
                                 ? nlohmann::json(nullptr)
                                 : nlohmann::json(std::to_string(rows->getInt64("parent_run_id")))},
             {"actions", nlohmann::json::parse(rows->getString("actions").c_str())}});
      }
      return history;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] listRuleRuns: " << error.what() << '\n';
      return nullptr;
    }
  }

  nlohmann::json listRooms(const std::string& householdId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT r.id, r.name, r.floor, d.id AS device_id FROM rooms r "
          "LEFT JOIN devices d ON d.room_id = r.id AND d.household_id = r.household_id "
          "WHERE r.household_id = ? ORDER BY r.id, d.id"));
      statement->setString(1, householdId);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      auto rooms = nlohmann::json::array();
      while (rows->next()) {
        const std::string id = rows->getString("id").c_str();
        if (rooms.empty() || rooms.back().at("id") != id) {
          const RoomRecord room{id,
                                householdId,
                                rows->getString("name").c_str(),
                                rows->isNull("floor")
                                    ? std::nullopt
                                    : std::optional<std::string>{rows->getString("floor").c_str()},
                                {}};
          rooms.push_back(room.toJson());
        }
        if (!rows->isNull("device_id")) {
          rooms.back().at("deviceIds").push_back(rows->getString("device_id").c_str());
        }
      }
      return rooms;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] listRooms: " << error.what() << '\n';
      return nullptr;
    }
  }

  std::optional<bool> saveRoom(const RoomRecord& room, bool creating) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          creating ? "INSERT INTO rooms (name, floor, household_id, id) "
                     "VALUES (?, NULLIF(?, ''), ?, ?)"
                   : "UPDATE rooms SET name = ?, floor = NULLIF(?, '') "
                     "WHERE household_id = ? AND id = ?"));
      statement->setString(1, room.name);
      statement->setString(2, room.floor.value_or(""));
      statement->setString(3, room.householdId);
      statement->setString(4, room.id);
      if (statement->executeUpdate() > 0) {
        return true;
      }
      // A repeat update can leave the row unchanged.
      return roomExists(room.householdId, room.id);
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] saveRoom: " << error.what() << '\n';
      return std::nullopt;
    }
  }

  std::optional<bool> deleteRoom(const std::string& householdId, const std::string& id) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement("DELETE FROM rooms WHERE household_id = ? AND id = ?"));
      statement->setString(1, householdId);
      statement->setString(2, id);
      return statement->executeUpdate() > 0;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] deleteRoom: " << error.what() << '\n';
      return std::nullopt;
    }
  }

  std::optional<bool> assignDeviceRoom(const std::string& householdId, const std::string& deviceId,
                                       const std::optional<std::string>& roomId) override {
    const auto lock = acquire();
    try {
      if (roomId && !roomExists(householdId, *roomId)) {
        return false;
      }
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "UPDATE devices SET room_id = NULLIF(?, '') WHERE household_id = ? AND id = ?"));
      statement->setString(1, roomId.value_or(""));
      statement->setString(2, householdId);
      statement->setString(3, deviceId);
      if (statement->executeUpdate() > 0) {
        return true;
      }
      std::unique_ptr<sql::PreparedStatement> check(
          connection_->prepareStatement("SELECT 1 FROM devices WHERE household_id = ? AND id = ? "
                                        "AND room_id <=> NULLIF(?, '')"));
      check->setString(1, householdId);
      check->setString(2, deviceId);
      check->setString(3, roomId.value_or(""));
      std::unique_ptr<sql::ResultSet> rows(check->executeQuery());
      return rows->next();
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] assignDeviceRoom: " << error.what() << '\n';
      return std::nullopt;
    }
  }

  std::vector<DeviceRecord> listDevices(const std::string& householdId) override {
    const auto lock = acquire();
    std::vector<DeviceRecord> result;
    try {
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement(DEVICE_SELECT + std::string{" WHERE d.household_id = ?"}));
      statement->setString(1, householdId);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      while (rows->next()) {
        result.push_back(readDevice(*rows));
      }
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] listDevices: " << error.what() << '\n';
    }
    return result;
  }

  std::optional<DeviceRecord> findDevice(const std::string& deviceId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement(DEVICE_SELECT + std::string{" WHERE d.id = ?"}));
      statement->setString(1, deviceId);
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      if (!rows->next()) {
        return std::nullopt;
      }
      return readDevice(*rows);
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] findDevice: " << error.what() << '\n';
      return std::nullopt;
    }
  }

  bool saveDevice(const DeviceRecord& record) override { return saveDevices({record}); }

  bool saveDevices(const std::vector<DeviceRecord>& records) override {
    const auto lock = acquire();
    try {
      connection_->setAutoCommit(false);
      for (const auto& record : records) {
        writeDevice(record);
      }
      connection_->commit();
      connection_->setAutoCommit(true);
      return true;
    } catch (const std::exception&) {
      try {
        connection_->rollback();
        connection_->setAutoCommit(true);
      } catch (const sql::SQLException&) {
      }
      std::cerr << "[db] could not save device registrations\n";
      return false;
    }
  }

  bool deleteDevice(const std::string& deviceId) override {
    const auto lock = acquire();
    try {
      // The subtype rows and audit events cascade from devices.id.
      std::unique_ptr<sql::PreparedStatement> statement(
          connection_->prepareStatement("DELETE FROM devices WHERE id = ?"));
      statement->setString(1, deviceId);
      return statement->executeUpdate() > 0;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] deleteDevice: " << error.what() << '\n';
      return false;
    }
  }

  std::optional<nlohmann::json> listDeviceActivity(const std::string& householdId,
                                                   const std::string& deviceId) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "SELECT CAST(e.id AS CHAR) AS event_id, "
          "UNIX_TIMESTAMP(e.created_at) AS occurred_at, "
          "e.actor_type, COALESCE(u.name, r.name) AS actor_name, "
          "e.command, e.succeeded "
          "FROM device_events e JOIN devices d ON d.id = e.device_id "
          "LEFT JOIN users u ON e.actor_type = 'USER' AND u.id = "
          "e.actor_id "
          "LEFT JOIN automation_rules r ON e.actor_type = 'RULE' AND r.id "
          "= e.actor_id "
          "AND r.household_id = d.household_id "
          "WHERE d.household_id = ? AND e.device_id = ? "
          "ORDER BY e.created_at DESC, e.id DESC LIMIT ?"));
      statement->setString(1, householdId);
      statement->setString(2, deviceId);
      statement->setInt(3, static_cast<int32_t>(DEVICE_ACTIVITY_LIMIT));
      std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
      auto activity = nlohmann::json::array();
      while (rows->next()) {
        const std::string actorName = rows->getString("actor_name").c_str();
        activity.push_back(
            {{"id", std::string(rows->getString("event_id").c_str())},
             {"occurredAt", rows->getInt64("occurred_at")},
             {"actorType", std::string(rows->getString("actor_type").c_str())},
             {"actorName", actorName.empty() ? nlohmann::json(nullptr) : nlohmann::json(actorName)},
             {"command", std::string(rows->getString("command").c_str())},
             {"succeeded", rows->getBoolean("succeeded")}});
      }
      return activity;
    } catch (const sql::SQLException&) {
      std::cerr << "[db] device activity read failed\n";
      return std::nullopt;
    }
  }

  bool recordEvent(const std::string& deviceId, const std::string& actorType,
                   const std::string& actorId, const std::string& command,
                   const nlohmann::json& payload, bool succeeded) override {
    const auto lock = acquire();
    try {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "INSERT INTO device_events (device_id, actor_type, actor_id, "
          "command, payload, "
          "succeeded) VALUES (?, ?, ?, ?, ?, ?)"));
      statement->setString(1, deviceId);
      statement->setString(2, actorType);
      statement->setString(3, actorId);
      statement->setString(4, command);
      statement->setString(5, payload.dump());
      statement->setBoolean(6, succeeded);
      statement->executeUpdate();
      return true;
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] recordEvent: " << error.what() << '\n';
      return false;
    }
  }

 private:
  bool roomExists(const std::string& householdId, const std::string& id) {
    std::unique_ptr<sql::PreparedStatement> statement(
        connection_->prepareStatement("SELECT 1 FROM rooms WHERE household_id = ? AND id = ?"));
    statement->setString(1, householdId);
    statement->setString(2, id);
    std::unique_ptr<sql::ResultSet> rows(statement->executeQuery());
    return rows->next();
  }

  // Subtype columns come back NULL for the other device types; readDevice only
  // reads the ones matching device_type.
  static constexpr const char* DEVICE_SELECT =
      "SELECT d.id, d.household_id, d.room_id, d.name, d.ip_address, d.device_type, "
      "d.status, d.power_on, d.metadata, "
      "l.brightness, l.color, s.connected, s.volume, s.playback_state, "
      "s.current_track "
      "FROM devices d "
      "LEFT JOIN device_light l ON l.device_id = d.id "
      "LEFT JOIN device_speaker s ON s.device_id = d.id";

  static DeviceRecord readDevice(sql::ResultSet& rows) {
    DeviceRecord record;
    record.id = rows.getString("id").c_str();
    record.householdId = rows.isNull("household_id") ? "" : rows.getString("household_id").c_str();
    if (!rows.isNull("room_id")) {
      record.roomId = rows.getString("room_id").c_str();
    }
    record.name = rows.getString("name").c_str();
    record.ipAddress = rows.getString("ip_address").c_str();
    record.deviceType = rows.getString("device_type").c_str();
    record.status = rows.getString("status").c_str();
    record.powerOn = rows.getBoolean("power_on");
    if (!rows.isNull("metadata")) {
      nlohmann::json metadata =
          nlohmann::json::parse(rows.getString("metadata").c_str(), nullptr, false);
      if (metadata.is_object()) {
        record.metadata = std::move(metadata);
      }
    }

    if (record.deviceType == "light" && !rows.isNull("brightness")) {
      record.attributes["brightness"] = rows.getInt("brightness");
      record.attributes["color"] = rows.getString("color").c_str();
    } else if (record.deviceType == "speaker" && !rows.isNull("volume")) {
      record.attributes["connected"] = rows.getBoolean("connected");
      record.attributes["volume"] = rows.getInt("volume");
      record.attributes["playbackState"] = rows.getString("playback_state").c_str();
      record.attributes["currentTrack"] =
          rows.isNull("current_track") ? "" : rows.getString("current_track").c_str();
    }
    return record;
  }

  void writeDevice(const DeviceRecord& record) {
    std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
        "INSERT INTO devices (id, household_id, name, ip_address, "
        "device_type, status, "
        "power_on, metadata) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
        "ON DUPLICATE KEY UPDATE "
        "room_id = IF(household_id <=> VALUES(household_id), room_id, NULL), "
        "household_id = VALUES(household_id), "
        "name = VALUES(name), "
        "ip_address = VALUES(ip_address), status = VALUES(status), "
        "power_on = VALUES(power_on), metadata = VALUES(metadata)"));
    statement->setString(1, record.id);
    statement->setString(2, record.householdId);
    statement->setString(3, record.name);
    statement->setString(4, record.ipAddress);
    statement->setString(5, record.deviceType);
    statement->setString(6, record.status);
    statement->setBoolean(7, record.powerOn);
    statement->setString(8, record.metadata.is_object() ? record.metadata.dump() : "{}");
    statement->executeUpdate();
    saveSubtype(record);
  }

  void saveSubtype(const DeviceRecord& record) {
    if (record.deviceType == "light") {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "INSERT INTO device_light (device_id, brightness, color) VALUES "
          "(?, ?, ?) "
          "ON DUPLICATE KEY UPDATE brightness = VALUES(brightness), color "
          "= VALUES(color)"));
      statement->setString(1, record.id);
      statement->setInt(2, record.attributes.value("brightness", 100));
      statement->setString(3, record.attributes.value("color", std::string{"#FFFFFF"}));
      statement->executeUpdate();
      return;
    }

    if (record.deviceType == "speaker") {
      std::unique_ptr<sql::PreparedStatement> statement(connection_->prepareStatement(
          "INSERT INTO device_speaker (device_id, connected, volume, "
          "playback_state, "
          "current_track) VALUES (?, ?, ?, ?, ?) "
          "ON DUPLICATE KEY UPDATE connected = VALUES(connected), volume = "
          "VALUES(volume), "
          "playback_state = VALUES(playback_state), current_track = "
          "VALUES(current_track)"));
      statement->setString(1, record.id);
      statement->setBoolean(2, record.attributes.value("connected", false));
      statement->setInt(3, record.attributes.value("volume", 30));
      statement->setString(4, record.attributes.value("playbackState", std::string{"STOPPED"}));
      statement->setString(5, record.attributes.value("currentTrack", std::string{}));
      statement->executeUpdate();
    }
  }

  // Managed hosts (Railway, RDS, ...) drop idle connections via wait_timeout or the TCP proxy,
  // and the connector only notices on the next query ("Server has gone away"). Ping under the
  // lock before every operation and reconnect when the link is dead.
  std::unique_lock<std::recursive_mutex> acquire() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (!isAlive()) {
      reconnect();
    }
    return lock;
  }

  bool isAlive() const {
    try {
      return connection_ != nullptr && !connection_->isClosed() &&
             connection_->isValid(VALIDATION_TIMEOUT_SECONDS);
    } catch (const sql::SQLException&) {
      return false;
    }
  }

  std::unique_ptr<sql::Connection> open() const {
    sql::Driver* driver = sql::mariadb::get_driver_instance();
    sql::Properties properties({{"user", config_.user}, {"password", config_.password}});
    return std::unique_ptr<sql::Connection>(driver->connect(config_.connectionUrl(), properties));
  }

  // Keeps the old connection when the reconnect fails, so callers still hit a catchable
  // SQLException instead of a null pointer.
  void reconnect() {
    std::cerr << "[db] connection lost; reconnecting\n";
    try {
      if (auto fresh = open()) {
        connection_ = std::move(fresh);
      }
    } catch (const sql::SQLException& error) {
      std::cerr << "[db] reconnect failed: " << error.what() << '\n';
    }
  }

  static constexpr int VALIDATION_TIMEOUT_SECONDS = 2;

  mutable std::recursive_mutex mutex_;
  DatabaseConfig config_;
  std::unique_ptr<sql::Connection> connection_;
};

}  // namespace
#endif  // HOMESTR_HAS_MARIADB

std::unique_ptr<Database> makeDatabase(const DatabaseConfig& config) {
#if HOMESTR_HAS_MARIADB
  return std::make_unique<MariaDbDatabase>(config);
#else
  (void)config;
  std::cerr << "[db] built without MariaDB Connector/C++; using the in-memory "
               "repository\n";
  return std::make_unique<InMemoryDatabase>();
#endif
}

}  // namespace homestr
