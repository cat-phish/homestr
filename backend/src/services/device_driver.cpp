#include "homestr/services/device_driver.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <httplib.h>

#include "homestr/services/database.hpp"
#include "homestr/services/hue_driver.hpp"

namespace homestr {
namespace {

class EchoDriver final : public DeviceDriver {
 public:
  EchoDriver(bool configured, std::string hardwareAddress)
      : configured_(configured), hardwareAddress_(std::move(hardwareAddress)) {}

  DriverResult send(const SmartDevice&, std::string_view command,
                    const nlohmann::json& params) override {
    if (!configured_) {
      return DriverResult::unreachable("The Echo adapter is not configured for this address.");
    }
    if (!params.is_object()) {
      return DriverResult::rejected("Echo command parameters must be an object.");
    }

    httplib::Client adapter("http://echo-adapter:8090");
    adapter.set_connection_timeout(1, 0);
    adapter.set_read_timeout(7, 0);
    adapter.set_write_timeout(1, 0);
    nlohmann::json request = {{"command", command}, {"params", params}};
    if (!hardwareAddress_.empty()) {
      request["hardwareAddress"] = hardwareAddress_;
    }
    const auto response = adapter.Post("/command", request.dump(), "application/json");
    if (!response) {
      return DriverResult::unreachable("Could not reach the Echo adapter.");
    }

    const auto body = nlohmann::json::parse(response->body, nullptr, false);
    if (!body.is_object()) {
      return DriverResult::unreachable("Invalid response from the Echo adapter.");
    }
    const auto error = body.find("error");
    const std::string message = error != body.end() && error->is_string()
                                    ? error->get<std::string>()
                                    : "Echo command failed.";
    if (response->status != 200 && response->status != 409) {
      return DriverResult::unreachable(message);
    }

    auto result = response->status == 200 ? DriverResult::sent() : DriverResult::rejected(message);
    const auto state = body.find("state");
    if (state == body.end() && response->status == 409) {
      return result;
    }
    if (state == body.end() || !state->is_object() || !state->contains("playbackState") ||
        !state->at("playbackState").is_string() || !state->contains("volume") ||
        !state->at("volume").is_number_integer() || !state->contains("muted") ||
        !state->at("muted").is_boolean()) {
      return DriverResult::unreachable("Invalid media state from the Echo adapter.");
    }
    const auto& playback = state->at("playbackState");
    const auto& volume = state->at("volume");
    if ((playback != "PLAYING" && playback != "PAUSED" && playback != "STOPPED") || volume < 0 ||
        volume > 100) {
      return DriverResult::unreachable("Invalid media state from the Echo adapter.");
    }
    auto parsedPlayback = PlaybackState::Stopped;
    if (playback == "PLAYING") {
      parsedPlayback = PlaybackState::Playing;
    } else if (playback == "PAUSED") {
      parsedPlayback = PlaybackState::Paused;
    }
    for (const char* capability :
         {"supportsPause", "supportsResume", "supportsStop", "supportsMute"}) {
      if (!state->contains(capability) || !state->at(capability).is_boolean()) {
        return DriverResult::unreachable("Invalid capabilities from the Echo adapter.");
      }
    }
    const auto mac = body.find("hardwareAddress");
    if (mac == body.end() || !mac->is_string()) {
      return DriverResult::unreachable("Missing hardware address from the Echo adapter.");
    }
    result.hardwareAddress = mac->get<std::string>();
    if (result.hardwareAddress.size() != 12 ||
        result.hardwareAddress.find_first_not_of("0123456789abcdef") != std::string::npos ||
        (!hardwareAddress_.empty() && result.hardwareAddress != hardwareAddress_)) {
      return DriverResult::unreachable("Unexpected hardware address from the Echo adapter.");
    }
    result.speakerReport = SpeakerReport{parsedPlayback,
                                         volume.get<int>(),
                                         state->at("muted").get<bool>(),
                                         state->at("supportsPause").get<bool>(),
                                         state->at("supportsResume").get<bool>(),
                                         state->at("supportsStop").get<bool>(),
                                         state->at("supportsMute").get<bool>()};
    return result;
  }

 private:
  bool configured_;
  std::string hardwareAddress_;
};

}  // namespace

DriverFactory defaultDriverFactory() {
  const char* host = std::getenv("HOMESTR_ECHO_HOST");
  return [config = HueConfig::fromEnvironment(), echoHost = std::string{host ? host : ""}](
             const DeviceRecord& record) -> std::unique_ptr<DeviceDriver> {
    if (!record.metadata.is_object()) {
      return nullptr;
    }
    const auto driver = record.metadata.find("driver");
    if (driver == record.metadata.end() || !driver->is_string()) {
      return nullptr;
    }
    const auto& driverName = driver->get_ref<const std::string&>();
    if (driverName.empty()) {
      return nullptr;
    }
    if (driverName == "esphome" && record.deviceType == "speaker") {
      const auto mac = record.metadata.find("hardwareAddress");
      return std::make_unique<EchoDriver>(!echoHost.empty() && record.ipAddress == echoHost,
                                          mac != record.metadata.end() && mac->is_string()
                                              ? mac->get<std::string>()
                                              : std::string{});
    }
    if (driverName == "hue" && record.deviceType == "light") {
      const std::string lightId = record.metadata.value("lightId", std::string{});
      if (!config.valid() || lightId.empty()) {
        std::cerr << "[driver] device " << record.id
                  << ": hue needs HUE_BRIDGE_URL, HUE_USERNAME and metadata.lightId; "
                     "staying simulated\n";
        return nullptr;
      }
      return std::make_unique<HueDriver>(config, lightId, record.metadata.value("color", true));
    }
    std::cerr << "[driver] device " << record.id << ": unknown driver '" << driverName << "' for "
              << record.deviceType << "; staying simulated\n";
    return nullptr;
  };
}

std::string echoDeviceId(const std::string& hardwareAddress) {
  return "6ca1f57e-4ef0-8eca-8f13-" + hardwareAddress;
}

namespace {

DeviceRecord bridgeCandidate(const std::string& identity, const std::string& url) {
  DeviceRecord record;
  record.id = hueDeviceId("bridge:" + identity);
  record.name = "Philips Hue Bridge";
  record.ipAddress = hueBridgeHost(url);
  record.status = "ONLINE";
  record.metadata = {{"driver", "hue-bridge"}, {"identity", identity}, {"url", url}};
  return record;
}

std::vector<DeviceRecord> lanCandidates(const std::filesystem::path& file,
                                        const std::string& echoHost, int echoPort) {
  if (file.empty()) {
    return {};
  }
  std::error_code error;
  const auto modified = std::filesystem::last_write_time(file, error);
  if (error ||
      std::filesystem::file_time_type::clock::now() - modified > std::chrono::seconds(30)) {
    throw DiscoveryError("LAN discovery is unavailable. Wait a moment and scan again.");
  }
  std::ifstream stream(file);
  const auto records = nlohmann::json::parse(stream, nullptr, false);
  if (!records.is_array()) {
    throw DiscoveryError("Could not read LAN discovery results.");
  }
  std::vector<DeviceRecord> found;
  for (const auto& entry : records) {
    const auto kind = entry.value("kind", std::string{});
    const auto identity = entry.value("identity", std::string{});
    const auto address = entry.value("address", std::string{});
    in_addr parsed{};
    if (inet_pton(AF_INET, address.c_str(), &parsed) != 1 ||
        identity.find_first_not_of("0123456789abcdef") != std::string::npos) {
      continue;
    }
    if (kind == "hue" && identity.size() == 16) {
      found.push_back(bridgeCandidate(identity, "http://" + address));
    } else if (kind == "echo" && identity.size() == 12) {
      const auto hostname = entry.value("hostname", std::string{});
      const bool configured = !echoHost.empty() && (echoHost == address || echoHost == hostname) &&
                              entry.value("port", 0) == echoPort;
      DeviceRecord record;
      record.id = echoDeviceId(identity);
      record.name = entry.value("name", std::string{"Echo Dot"});
      record.ipAddress = configured ? echoHost : address;
      record.deviceType = "speaker";
      record.status = "ONLINE";
      record.metadata = {
          {"driver", "esphome"}, {"hardwareAddress", identity}, {"canRegister", configured}};
      if (configured) {
        found.insert(found.begin(), std::move(record));
      } else {
        found.push_back(std::move(record));
      }
    }
  }
  return found;
}

}  // namespace

DiscoverySource defaultDiscoverySource() {
  const auto env = [](const char* name) {
    const char* value = std::getenv(name);
    return std::string{value ? value : ""};
  };
  const auto port = env("HOMESTR_ECHO_PORT");
  return
      [config = HueConfig::fromEnvironment(), file = env("HOMESTR_DISCOVERY_FILE"),
       host = env("HOMESTR_ECHO_HOST"), echoPort = port.empty() ? 26053 : std::atoi(port.c_str())] {
        auto found = lanCandidates(file, host, echoPort);
        if (!config.bridgeUrl.empty()) {
          const auto identity = hueBridgeIdentity(config);
          if (identity) {
            found.insert(found.begin(), bridgeCandidate(*identity, config.bridgeUrl));
          }
          if (auto lights = readHueLights(config)) {
            for (auto& light : *lights) {
              if (identity) {
                light.metadata["configuredBridge"] = hueDeviceId("bridge:" + *identity);
              }
              found.push_back(std::move(light));
            }
          } else if (found.empty()) {
            throw DiscoveryError("Could not scan the configured Hue bridge.");
          }
        }
        return found;
      };
}

}  // namespace homestr
