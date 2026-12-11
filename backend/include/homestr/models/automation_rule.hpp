#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace homestr {

enum class TriggerType { Schedule, DeviceState, Manual };

std::string_view toString(TriggerType type);

TriggerType parseTriggerType(std::string_view text);

// One step of AutomationRule::execute(), mapped to a row of
// `automation_actions`.
struct RuleAction {
  std::string deviceId;
  std::string command;
  nlohmann::json params = nlohmann::json::object();
};

// An event offered to evaluate().
struct TriggerEvent {
  std::string kind;  // "schedule" | "device_state" | "manual"
  std::string deviceId;
  nlohmann::json data = nlohmann::json::object();
  nlohmann::json previousState = nlohmann::json::object();
  std::int64_t parentRunId = 0;
};

// `AutomationRule` from the class diagram.
class AutomationRule {
 public:
  AutomationRule(std::string id, std::string name, TriggerType triggerType,
                 nlohmann::json triggerPayload, nlohmann::json condition = nullptr);

  const std::string& id() const noexcept { return id_; }

  const std::string& name() const noexcept { return name_; }

  bool enabled() const noexcept { return enabled_; }

  TriggerType triggerType() const noexcept { return triggerType_; }

  const nlohmann::json& triggerPayload() const noexcept { return triggerPayload_; }

  const nlohmann::json& condition() const noexcept { return condition_; }

  const std::vector<RuleAction>& actions() const noexcept { return actions_; }

  std::optional<std::int64_t> lastFiredAt() const noexcept { return lastFiredAt_; }

  void setLastFiredAt(std::optional<std::int64_t> instant) noexcept { lastFiredAt_ = instant; }

  void enable() noexcept { enabled_ = true; }

  void disable() noexcept { enabled_ = false; }

  void addAction(RuleAction action);

  // True when `event` satisfies the trigger. A disabled rule never matches, so
  // callers can evaluate every rule unconditionally.
  bool evaluate(const TriggerEvent& event) const;

  // Commands to dispatch when the rule fires. Empty for a disabled rule.
  std::vector<RuleAction> execute() const;

  nlohmann::json toJson() const;

 private:
  std::string id_;
  std::string name_;
  bool enabled_ = true;
  TriggerType triggerType_;
  nlohmann::json triggerPayload_;
  nlohmann::json condition_;
  std::vector<RuleAction> actions_;
  std::optional<std::int64_t> lastFiredAt_;
};

}  // namespace homestr
