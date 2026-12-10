#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "homestr/models/smart_device.hpp"
#include "homestr/models/smart_speaker.hpp"
#include "homestr/services/database.hpp"

namespace homestr {

// What happened when a driver tried to deliver a command.
enum class DriverStatus {
  Sent,         // the device accepted it; apply it to the model
  Rejected,     // invalid or unsupported command; nothing was sent
  Unreachable,  // transport failure or device-side error; the device goes ERROR
};

struct DriverResult {
  DriverStatus status = DriverStatus::Rejected;
  std::string error;  // empty when Sent
  std::optional<SpeakerReport> speakerReport;
  std::string hardwareAddress;

  static DriverResult sent() { return {DriverStatus::Sent, {}, std::nullopt, {}}; }

  static DriverResult rejected(std::string reason) {
    return {DriverStatus::Rejected, std::move(reason), std::nullopt, {}};
  }

  static DriverResult unreachable(std::string reason) {
    return {DriverStatus::Unreachable, std::move(reason), std::nullopt, {}};
  }
};

// Transport to one physical device. DeviceManager calls `send` before it
// mutates the model, so the model only records state the device confirmed.
// `device` is the state before the command.
class DeviceDriver {
 public:
  virtual ~DeviceDriver() = default;

  virtual DriverResult send(const SmartDevice& device, std::string_view command,
                            const nlohmann::json& params) = 0;
};

// Builds the driver named by `record.metadata["driver"]`, or nullptr for a
// device without one, which stays simulated.
using DriverFactory = std::function<std::unique_ptr<DeviceDriver>(const DeviceRecord&)>;

// Configures the Hue and ESPHome drivers from the deployment environment.
DriverFactory defaultDriverFactory();

class DiscoveryError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Returns registration candidates with metadata. DeviceManager calls this outside its lock.
using DiscoverySource = std::function<std::vector<DeviceRecord>()>;

// Stable id shared by ESPHome discovery and registration.
std::string echoDeviceId(const std::string& hardwareAddress);

// LAN advertisements and lights from the configured Hue bridge.
DiscoverySource defaultDiscoverySource();

}  // namespace homestr
