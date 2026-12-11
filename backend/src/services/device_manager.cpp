#include "homestr/services/device_manager.hpp"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "homestr/models/light.hpp"
#include "homestr/models/smart_device.hpp"
#include "homestr/models/smart_speaker.hpp"
#include "homestr/services/hue_driver.hpp"

namespace homestr {
namespace {

bool isEcho(const nlohmann::json& metadata) {
  return metadata.contains("driver") && metadata.at("driver") == "esphome";
}

bool isHueBridge(const nlohmann::json& metadata) {
  return metadata.contains("driver") && metadata.at("driver") == "hue-bridge";
}

void applySpeakerState(SmartSpeaker& speaker, const DriverResult& result) {
  if (result.speakerReport) {
    speaker.setStatus(DeviceStatus::Online);
    speaker.applyReport(*result.speakerReport);
  } else if (result.status == DriverStatus::Unreachable) {
    speaker.setStatus(DeviceStatus::Error);
    speaker.disconnect();
  }
}

}  // namespace

DeviceManager::DeviceManager(Database& database, DriverFactory driverFactory,
                             DiscoverySource discovery)
    : database_(database),
      driverFactory_(std::move(driverFactory)),
      discovery_(std::move(discovery)) {}

void DeviceManager::bind(const DeviceRecord& record) {
  Binding binding;
  binding.metadata = record.metadata.is_object() ? record.metadata : nlohmann::json::object();
  if (binding.metadata.contains("bridgeId")) {
    const auto bridge = bindings_.find(binding.metadata.at("bridgeId").get<std::string>());
    const auto lightId = binding.metadata.value("lightId", std::string{});
    if (bridge != bindings_.end() && isHueBridge(bridge->second.metadata) && !lightId.empty()) {
      const auto& metadata = bridge->second.metadata;
      const HueConfig config{metadata.at("url").get<std::string>(),
                             metadata.at("username").get<std::string>()};
      binding.driver =
          std::make_shared<HueDriver>(config, lightId, binding.metadata.value("color", true));
    }
  } else if (!isHueBridge(binding.metadata) && driverFactory_) {
    binding.driver = driverFactory_(record);
  }
  bindings_[record.id] = std::move(binding);
}

std::unique_ptr<SmartDevice> DeviceManager::materialise(const DeviceRecord& record) {
  std::unique_ptr<SmartDevice> device;

  if (record.deviceType == "light") {
    auto light = std::make_unique<Light>(record.id, record.name, record.ipAddress);
    light->setStatus(DeviceStatus::Online);
    light->setBrightness(record.attributes.value("brightness", 100));
    light->setColor(record.attributes.value("color", std::string{"#FFFFFF"}));
    if (record.powerOn) {
      light->turnOn();
    }
    light->setStatus(parseDeviceStatus(record.status));
    return light;
  } else if (record.deviceType == "speaker") {
    const bool echo = isEcho(record.metadata);
    auto speaker = std::make_unique<SmartSpeaker>(record.id, record.name, record.ipAddress, echo);
    if (!echo) {
      speaker->setStatus(parseDeviceStatus(record.status));
      if (record.attributes.value("connected", false)) {
        speaker->connect();
      }
      speaker->setVolume(record.attributes.value("volume", 30));
    }
    device = std::move(speaker);
  } else {
    device = std::make_unique<GenericDevice>(record.id, record.name, record.ipAddress);
    device->setStatus(parseDeviceStatus(record.status));
  }

  if (record.powerOn) {
    device->turnOn();
  }
  return device;
}

DeviceRecord DeviceManager::project(const SmartDevice& device) const {
  DeviceRecord record;
  record.id = device.id();
  record.householdId = householdId_;
  record.name = device.name();
  record.ipAddress = device.ipAddress();
  record.deviceType = std::string{device.type()};
  record.status = std::string{toString(device.status())};
  record.powerOn = device.isOn();
  // Carry the driver configuration through: saveDevice is an upsert.
  if (const auto binding = bindings_.find(device.id()); binding != bindings_.end()) {
    record.metadata = binding->second.metadata;
  }

  // Keep the subtype attributes out of toJson()'s transport keys: the record
  // mirrors the subtype tables.
  const nlohmann::json state = device.toJson();
  if (record.deviceType == "light") {
    record.attributes["brightness"] = state.value("brightness", 100);
    record.attributes["color"] = state.value("color", std::string{"#FFFFFF"});
  } else if (record.deviceType == "speaker") {
    record.attributes["connected"] = state.value("connected", false);
    record.attributes["volume"] = state.value("volume", 30);
    record.attributes["playbackState"] = state.value("playbackState", std::string{"STOPPED"});
    record.attributes["currentTrack"] = state.value("currentTrack", std::string{});
  }
  return record;
}

std::size_t DeviceManager::loadHousehold(const std::string& householdId) {
  std::vector<DeviceRecord> records = database_.listDevices(householdId);

  const std::lock_guard<std::mutex> lock(mutex_);
  householdId_ = householdId;
  devices_.clear();
  bindings_.clear();
  devices_.reserve(records.size());
  for (const auto& record : records) {
    if (isHueBridge(record.metadata)) {
      bind(record);
    }
  }
  for (auto& record : records) {
    if (!isHueBridge(record.metadata)) {
      bind(record);
    }
    if (record.metadata.contains("bridgeId") && !bindings_.at(record.id).driver) {
      record.status = "OFFLINE";
    }
    devices_.push_back(materialise(record));
  }
  return devices_.size();
}

std::vector<DeviceRecord> DeviceManager::discover() {
  // The source may hit the network; keep that outside the lock.
  std::vector<DeviceRecord> found = discovery_ ? discovery_() : std::vector<DeviceRecord>{};

  const std::lock_guard<std::mutex> lock(mutex_);
  std::unordered_set<std::string> seen;
  std::erase_if(found, [&](const DeviceRecord& candidate) {
    if (!seen.insert(candidate.id).second || bindings_.contains(candidate.id)) {
      return true;
    }
    const auto configuredBridge = candidate.metadata.value("configuredBridge", std::string{});
    const auto driver = candidate.metadata.value("driver", std::string{});
    const auto lightId = candidate.metadata.value("lightId", std::string{});
    if (lightId.empty()) {
      return false;
    }
    return std::any_of(devices_.begin(), devices_.end(), [&](const auto& device) {
      const auto& metadata = bindings_.at(device->id()).metadata;
      return (!configuredBridge.empty() &&
              (device->id() == configuredBridge ||
               metadata.value("bridgeId", std::string{}) == configuredBridge)) ||
             (device->ipAddress() == candidate.ipAddress &&
              metadata.value("driver", std::string{}) == driver &&
              metadata.value("lightId", std::string{}) == lightId);
    });
  });
  return found;
}

bool DeviceManager::registerDevice(const DeviceRecord& record) {
  if (isHueBridge(record.metadata) || record.metadata.contains("bridgeId")) {
    return false;
  }
  return registerDevice(record, std::nullopt);
}

CommandResult DeviceManager::pairHueBridge(const std::string& bridgeId) {
  const auto candidates = discover();
  const auto candidate = std::find_if(
      candidates.begin(), candidates.end(),
      [&](const auto& record) { return record.id == bridgeId && isHueBridge(record.metadata); });
  if (candidate == candidates.end()) {
    return CommandResult::failure("Scan for the Hue bridge again before adding it.");
  }

  const std::lock_guard<std::mutex> lock(mutex_);
  if (bindings_.contains(bridgeId) || householdId_.empty()) {
    return CommandResult::failure(
        "The Hue bridge is already registered or the household is unavailable.");
  }
  auto bridge = *candidate;
  bridge.householdId = householdId_;
  HueConfig config{bridge.metadata.at("url").get<std::string>(), {}};
  const auto authorized =
      authorizeHueBridge(config, bridge.metadata.at("identity").get<std::string>());
  if (!authorized.ok) {
    return authorized;
  }
  auto lights = readHueLights(config);
  if (!lights) {
    return CommandResult::failure(
        "The Hue bridge authorized HomeStr, but its lights could not be read.");
  }
  bridge.metadata["username"] = config.username;

  std::vector<DeviceRecord> records{bridge};
  std::unordered_set<std::string> imported;
  for (auto& light : *lights) {
    const auto uniqueId = light.metadata.at("uniqueId").get<std::string>();
    if (uniqueId.empty()) {
      continue;
    }
    const auto match = std::find_if(devices_.begin(), devices_.end(), [&](const auto& device) {
      if (device->type() != "light") {
        return false;
      }
      const auto& metadata = bindings_.at(device->id()).metadata;
      const auto owner = metadata.value("bridgeId", std::string{});
      if (!owner.empty() && owner != bridgeId) {
        return false;
      }
      if (device->id() == light.id || metadata.value("uniqueId", std::string{}) == uniqueId) {
        return true;
      }
      // Older manually registered lights may only have their bridge address and number.
      return owner.empty() && metadata.value("driver", std::string{}) == "hue" &&
             metadata.value("uniqueId", std::string{}).empty() &&
             device->ipAddress() == light.ipAddress &&
             metadata.value("lightId", std::string{}) ==
                 light.metadata.at("lightId").get<std::string>();
    });
    if (match != devices_.end()) {
      light.id = (*match)->id();
      light.name = (*match)->name();
      light.attributes["color"] = (*match)->toJson().at("color");
    } else if (bindings_.contains(light.id)) {
      return CommandResult::failure(
          "A Hue light identity conflicts with an existing registration.");
    }
    if (imported.insert(light.id).second) {
      light.householdId = householdId_;
      light.metadata["bridgeId"] = bridgeId;
      records.push_back(std::move(light));
    }
  }
  for (const auto& device : devices_) {
    if (bindings_.at(device->id()).metadata.value("bridgeId", std::string{}) == bridgeId &&
        !imported.contains(device->id())) {
      auto unavailable = project(*device);
      unavailable.status = "OFFLINE";
      unavailable.metadata["lightId"] = "";
      records.push_back(std::move(unavailable));
    }
  }
  if (!database_.saveDevices(records)) {
    return CommandResult::failure("Could not save the Hue bridge and its lights.");
  }
  for (const auto& record : records) {
    bind(record);
    auto device = materialise(record);
    const auto match = std::find_if(devices_.begin(), devices_.end(), [&](const auto& existing) {
      return existing->id() == record.id;
    });
    if (match != devices_.end()) {
      *match = std::move(device);
    } else {
      devices_.push_back(std::move(device));
    }
  }
  return CommandResult::success();
}

CommandResult DeviceManager::registerEcho(DeviceRecord& record) {
  const auto expected = record.metadata.value("hardwareAddress", std::string{});
  record.metadata = {{"driver", "esphome"}};
  if (!expected.empty()) {
    record.metadata["hardwareAddress"] = expected;
  }
  auto driver = driverFactory_ ? driverFactory_(record) : nullptr;
  if (!driver) {
    return CommandResult::failure("The Echo adapter is unavailable.");
  }
  auto speaker = materialise(record);
  const auto result = driver->send(*speaker, "connect", nlohmann::json::object());
  if (result.status != DriverStatus::Sent || !result.speakerReport ||
      result.hardwareAddress.empty() || (!expected.empty() && result.hardwareAddress != expected)) {
    return CommandResult::failure(result.error.empty() ? "The Echo did not report its identity."
                                                       : result.error);
  }
  record.id = echoDeviceId(result.hardwareAddress);
  record.metadata["hardwareAddress"] = result.hardwareAddress;
  record.status = "ONLINE";
  record.attributes = {{"connected", true},
                       {"volume", result.speakerReport->volume},
                       {"playbackState", toString(result.speakerReport->playback)}};
  if (!registerDevice(record, result.speakerReport)) {
    return CommandResult::failure("The Echo is already registered or could not be saved.");
  }
  return CommandResult::success();
}

bool DeviceManager::registerDevice(const DeviceRecord& record,
                                   const std::optional<SpeakerReport>& report) {
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto configuredBridge = record.metadata.value("configuredBridge", std::string{});
  if (!configuredBridge.empty() &&
      (bindings_.contains(configuredBridge) ||
       std::any_of(bindings_.begin(), bindings_.end(), [&](const auto& entry) {
         return entry.second.metadata.value("bridgeId", std::string{}) == configuredBridge;
       }))) {
    return false;
  }
  const bool echo = record.deviceType == "speaker" && isEcho(record.metadata);
  const bool known = std::any_of(devices_.begin(), devices_.end(), [&](const auto& device) {
    return device->id() == record.id ||
           (echo && device->type() == "speaker" && isEcho(bindings_.at(device->id()).metadata) &&
            device->ipAddress() == record.ipAddress);
  });
  if (known || !database_.saveDevice(record)) {
    return false;
  }

  if (householdId_.empty()) {
    householdId_ = record.householdId;
  }
  auto device = materialise(record);
  if (report) {
    device->setStatus(DeviceStatus::Online);
    static_cast<SmartSpeaker&>(*device).applyReport(*report);
  }
  devices_.push_back(std::move(device));
  bind(record);
  return true;
}

bool DeviceManager::unregisterDevice(const std::string& deviceId) {
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto match = std::find_if(devices_.begin(), devices_.end(),
                                  [&](const auto& device) { return device->id() == deviceId; });
  if (match == devices_.end() || !database_.deleteDevice(deviceId)) {
    return false;
  }
  if (isHueBridge(bindings_.at(deviceId).metadata)) {
    for (const auto& device : devices_) {
      auto& binding = bindings_.at(device->id());
      if (binding.metadata.value("bridgeId", std::string{}) == deviceId) {
        binding.driver.reset();
        device->setStatus(DeviceStatus::Offline);
      }
    }
  }
  devices_.erase(match);
  bindings_.erase(deviceId);
  return true;
}

void DeviceManager::refreshSpeakers() {
  struct Refresh {
    std::unique_ptr<SmartSpeaker> speaker;
    std::shared_ptr<DeviceDriver> driver;
    std::size_t commandRevision;
  };

  std::vector<Refresh> targets;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& device : devices_) {
      const auto& binding = bindings_.at(device->id());
      const auto* speaker = dynamic_cast<const SmartSpeaker*>(device.get());
      if (speaker && binding.driver && isEcho(binding.metadata)) {
        targets.push_back({std::make_unique<SmartSpeaker>(speaker->id(), speaker->name(),
                                                          speaker->ipAddress(), true),
                           binding.driver, binding.commandRevision});
      }
    }
  }
  for (const auto& target : targets) {
    const auto result = target.driver->send(*target.speaker, "connect", nlohmann::json::object());
    StateObserver observer;
    nlohmann::json before;
    nlohmann::json after;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      const auto binding = bindings_.find(target.speaker->id());
      // A command or registration change may have superseded this sample while it was in flight.
      if (binding == bindings_.end() || binding->second.driver != target.driver ||
          binding->second.commandRevision != target.commandRevision) {
        continue;
      }
      const auto match = std::find_if(devices_.begin(), devices_.end(), [&](const auto& device) {
        return device->id() == target.speaker->id();
      });
      auto& speaker = static_cast<SmartSpeaker&>(**match);
      before = speaker.toJson();
      applySpeakerState(speaker, result);
      after = speaker.toJson();
      observer = observer_;
    }
    if (before != after && observer) {
      observer(before, after);
    }
  }
}

RenameResult DeviceManager::renameDevice(const std::string& deviceId, std::string_view name,
                                         const std::string& actorId) {
  const auto first = name.find_first_not_of(" \t\r\n");
  const std::string trimmed =
      first == std::string_view::npos
          ? std::string{}
          : std::string{name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1)};
  if (trimmed.empty() || trimmed.size() > MAX_DEVICE_NAME_LENGTH) {
    return RenameResult::InvalidName;
  }

  bool saved;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto match = std::find_if(devices_.begin(), devices_.end(),
                                    [&deviceId](const std::unique_ptr<SmartDevice>& device) {
                                      return device->id() == deviceId;
                                    });
    if (match == devices_.end()) {
      return RenameResult::UnknownDevice;
    }
    const std::string previous = (*match)->name();
    (*match)->setName(trimmed);
    saved = database_.saveDevice(project(**match));
    if (!saved) {
      (*match)->setName(previous);
    }
  }

  database_.recordEvent(deviceId, actorId.empty() ? "SYSTEM" : "USER", actorId, "rename",
                        {{"name", trimmed}}, saved);
  return saved ? RenameResult::Renamed : RenameResult::StorageFailed;
}

SmartDevice* DeviceManager::findById(const std::string& deviceId) {
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto match = std::find_if(
      devices_.begin(), devices_.end(),
      [&deviceId](const std::unique_ptr<SmartDevice>& device) { return device->id() == deviceId; });
  return match == devices_.end() ? nullptr : match->get();
}

CommandResult DeviceManager::apply(SmartDevice& device, const std::string& command,
                                   const nlohmann::json& params) {
  if (command == "turnOn") {
    return device.turnOn() ? CommandResult::success()
                           : CommandResult::failure("device unreachable");
  }
  if (command == "turnOff") {
    return device.turnOff() ? CommandResult::success()
                            : CommandResult::failure("device unreachable");
  }

  if (auto* light = dynamic_cast<Light*>(&device); light != nullptr) {
    if (command == "setBrightness") {
      if (!params.contains("level") || !params.at("level").is_number_integer()) {
        return CommandResult::failure("setBrightness requires an integer 'level'");
      }
      return light->setBrightness(params.at("level").get<int>())
                 ? CommandResult::success()
                 : CommandResult::failure("device unreachable");
    }
    if (command == "setColor") {
      if (!params.contains("color") || !params.at("color").is_string()) {
        return CommandResult::failure("setColor requires a '#RRGGBB' 'color'");
      }
      return light->setColor(params.at("color").get<std::string>())
                 ? CommandResult::success()
                 : CommandResult::failure("invalid colour or device unreachable");
    }
  }

  if (auto* speaker = dynamic_cast<SmartSpeaker*>(&device); speaker != nullptr) {
    if (command == "play") {
      return speaker->play(params.value("track", std::string{}))
                 ? CommandResult::success()
                 : CommandResult::failure("speaker not connected");
    }
    if (command == "pause") {
      return speaker->pause() ? CommandResult::success()
                              : CommandResult::failure("speaker not connected");
    }
    if (command == "setVolume") {
      if (!params.contains("level") || !params.at("level").is_number_integer()) {
        return CommandResult::failure("setVolume requires an integer 'level'");
      }
      return speaker->setVolume(params.at("level").get<int>())
                 ? CommandResult::success()
                 : CommandResult::failure("speaker not connected");
    }
    if (command == "connect") {
      return speaker->connect() ? CommandResult::success()
                                : CommandResult::failure("device unreachable");
    }
  }

  return CommandResult::failure("unsupported command '" + command + "' for type " +
                                std::string{device.type()});
}

CommandResult DeviceManager::sendCommand(const std::string& deviceId, const std::string& command,
                                         const nlohmann::json& params, const std::string& actorId,
                                         const std::string& actorType) {
  CommandResult result;
  nlohmann::json before;
  nlohmann::json after;
  StateObserver observer;
  bool reportedState = false;

  {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto match = std::find_if(devices_.begin(), devices_.end(),
                                    [&deviceId](const std::unique_ptr<SmartDevice>& device) {
                                      return device->id() == deviceId;
                                    });
    if (match == devices_.end()) {
      return CommandResult::failure("unknown device " + deviceId);
    }
    SmartDevice& device = **match;
    before = device.toJson();
    auto& binding = bindings_.at(deviceId);
    DeviceDriver* driver = binding.driver.get();
    if (isHueBridge(binding.metadata)) {
      result = CommandResult::failure("Send light commands to a Hue light.");
    } else if (driver == nullptr && binding.metadata.contains("bridgeId")) {
      result =
          CommandResult::failure("The Hue light is unavailable. Check its bridge registration.");
    } else if (driver == nullptr) {
      result = apply(device, command, params);
    } else {
      ++binding.commandRevision;
      const DriverResult sent = driver->send(device, command, params);
      auto* speaker = dynamic_cast<SmartSpeaker*>(&device);
      if (speaker) {
        applySpeakerState(*speaker, sent);
        reportedState = sent.speakerReport.has_value() || sent.status == DriverStatus::Unreachable;
      }
      switch (sent.status) {
        case DriverStatus::Sent:
          // The device answered, so it is reachable whatever was stored.
          device.setStatus(DeviceStatus::Online);
          result = reportedState ? CommandResult::success() : apply(device, command, params);
          break;
        case DriverStatus::Unreachable:
          device.setStatus(DeviceStatus::Error);
          result = CommandResult::failure(sent.error);
          break;
        case DriverStatus::Rejected:
          result = CommandResult::failure(sent.error);
          break;
      }
    }
    after = device.toJson();
    observer = observer_;
    // Keep the upsert ordered with rename and removal of the registration.
    if (result.ok || (reportedState && before != after) ||
        before.value("status", "") != after.value("status", "")) {
      database_.saveDevice(project(device));
    }
  }
  database_.recordEvent(deviceId, actorId.empty() ? "SYSTEM" : actorType, actorId, command, params,
                        result.ok);
  if ((result.ok || reportedState) && before != after && observer) {
    observer(before, after);
  }
  return result;
}

void DeviceManager::setStateObserver(StateObserver observer) {
  const std::lock_guard<std::mutex> lock(mutex_);
  observer_ = std::move(observer);
}

nlohmann::json DeviceManager::publicState(const SmartDevice& device) const {
  auto state = device.toJson();
  if (isHueBridge(bindings_.at(device.id()).metadata)) {
    state["driver"] = "hue-bridge";
  }
  return state;
}

std::optional<nlohmann::json> DeviceManager::state(const std::string& deviceId) const {
  const std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& device : devices_) {
    if (device->id() == deviceId) {
      return publicState(*device);
    }
  }
  return std::nullopt;
}

nlohmann::json DeviceManager::snapshot() const {
  nlohmann::json devices = nlohmann::json::array();
  const std::lock_guard<std::mutex> lock(mutex_);
  for (const std::unique_ptr<SmartDevice>& device : devices_) {
    devices.push_back(publicState(*device));
  }
  return devices;
}

std::size_t DeviceManager::size() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return devices_.size();
}

}  // namespace homestr
