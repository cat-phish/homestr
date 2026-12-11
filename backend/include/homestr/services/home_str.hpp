#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "homestr/models/automation_rule.hpp"
#include "homestr/services/database.hpp"
#include "homestr/services/device_manager.hpp"
#include "homestr/services/schedule.hpp"

namespace homestr {

enum class RuleWriteStatus { Saved, Duplicate, NotFound, StorageError, InvalidTrigger };

struct RuleWriteResult {
  RuleWriteStatus status;
  std::string error = {};
  nlohmann::json rule = {};

  explicit operator bool() const noexcept { return status == RuleWriteStatus::Saved; }
};

struct RuleRunReport {
  nlohmann::json actions = nlohmann::json::array();
  bool truncated = false;
  // Actions still waiting on a delaySeconds when the call returned.
  std::size_t pendingActions = 0;
};

enum class LightTimerWriteStatus { Saved, Invalid, NotFound, Conflict, Forbidden, StorageError };

struct LightTimerWriteResult {
  LightTimerWriteStatus status;
  LightTimerRecord timer = {};
};

// `HomeStr` central controller: owns the Database and the DeviceManager and
// coordinates the automation rules between them. The controllers hold a
// reference to this object and nothing else.
class HomeStr {
 public:
  using Clock = std::function<std::int64_t()>;
  // Elapsed milliseconds from any fixed point; times delayed actions.
  using MillisClock = std::function<std::int64_t()>;
  using EventSink = std::function<void(const nlohmann::json&)>;
  static std::int64_t monotonicMillis();
  explicit HomeStr(std::unique_ptr<Database> database, Clock clock = Schedule::now,
                   MillisClock millis = monotonicMillis);

  // Connects the database and loads the household's devices and rules.
  bool start(const std::string& householdId);

  DeviceManager& devices() noexcept { return deviceManager_; }

  Database& database() noexcept { return *database_; }

  // Household loaded by start(); new accounts join it.
  const std::string& householdId() const noexcept { return householdId_; }

  CommandResult registerEcho(DeviceRecord& record);
  CommandResult pairHueBridge(const std::string& bridgeId);

  std::vector<AutomationRule> rules() const;

  // Persist before publishing changes; distinguish conflicts from storage failures.
  RuleWriteResult addRule(AutomationRule rule);
  RuleWriteResult updateRule(AutomationRule rule);

  RuleWriteResult setRuleEnabled(const std::string& ruleId, bool enabled);

  RuleWriteResult removeRule(const std::string& ruleId);

  // Evaluates every rule against `event` and dispatches the actions of those
  // that match. Returns the ids of the rules that fired.
  std::vector<std::string> handleEvent(const TriggerEvent& event, RuleRunReport* report = nullptr);

  std::optional<nlohmann::json> deviceActivity(const std::string& deviceId) const;

  // Renames through DeviceManager and pushes a `device_state` frame.
  RenameResult renameDevice(const std::string& deviceId, std::string_view name,
                            const std::string& actorId);

  // Unregisters the device, drops routine actions that target it (as the
  // schema cascade does), and pushes a snapshot. False for an unknown device.
  bool removeDevice(const std::string& deviceId);

  CommandResult sendCommand(const std::string& deviceId, const std::string& command,
                            const nlohmann::json& params, const std::string& actorId);
  LightTimerWriteResult createLightTimer(const std::string& deviceId, const std::string& creatorId,
                                         std::int64_t durationSeconds);
  LightTimerWriteResult cancelLightTimer(const std::string& deviceId, const std::string& timerId,
                                         const std::string& userId, bool admin);
  std::optional<bool> saveRoom(const std::optional<std::string>& id, const std::string& name,
                               const std::optional<std::string>& floor);
  std::optional<bool> removeRoom(const std::string& id);
  std::optional<bool> assignDeviceRoom(const std::string& deviceId,
                                       const std::optional<std::string>& roomId);
  nlohmann::json roomLayout() const;
  std::optional<nlohmann::json> turnOffLights(std::string_view group, bool byFloor,
                                              const std::string& actorId);
  void tickSchedules(std::int64_t now);
  // Runs actions whose delay has elapsed. Call about ten times a second; it
  // returns at once when nothing is waiting.
  void tickDeferred();
  void setEventSink(EventSink sink);
  nlohmann::json ruleJson(const AutomationRule& rule) const;

  // Payload of GET /dashboard: devices plus rule summaries.
  nlohmann::json dashboard() const;

 private:
  struct DispatchChain {
    std::unordered_set<std::string> visited;
    std::size_t actions = 0;
    bool truncated = false;
  };

  // A run whose next action is waiting on its delay. Held in memory only.
  struct WaitingRun {
    std::shared_ptr<DispatchChain> chain;
    std::string ruleId;
    std::string ruleName;
    std::int64_t runId = 0;
    std::vector<RuleAction> actions;
    std::size_t next = 0;
    nlohmann::json outcomes = nlohmann::json::array();
    std::string status = "SUCCEEDED";
    std::int64_t dueAtMs = 0;
  };

  std::vector<std::string> dispatch(std::shared_ptr<DispatchChain> chain, RuleRunReport* report,
                                    WaitingRun* resumed = nullptr);
  bool advance(WaitingRun& run, bool delayServed, RuleRunReport* report,
               const std::string& skipReason = {});
  void cancelWaiting(const std::string& ruleId);
  RuleWriteResult writeRule(AutomationRule rule, bool update);
  std::string validateTrigger(const AutomationRule& rule) const;
  nlohmann::json ruleJsonLocked(const AutomationRule& rule) const;
  void tickLightTimers(std::int64_t now);
  void publish(const nlohmann::json& event);
  void publishSnapshot();
  std::mutex snapshotMutex_;
  Clock clock_;
  MillisClock millis_;
  std::list<WaitingRun> waiting_;
  std::atomic<std::size_t> waitingCount_{0};
  mutable std::mutex sinkMutex_;
  EventSink eventSink_;
  std::recursive_mutex engineMutex_;
  bool dispatching_ = false;
  std::int64_t activeRunId_ = 0;
  std::deque<TriggerEvent> eventQueue_;
  std::unordered_map<std::string, std::int64_t> nextRuns_;
  std::int64_t lastSolarSearchDay_ = 0;
  std::unique_ptr<Database> database_;
  DeviceManager deviceManager_;
  mutable std::mutex rulesMutex_;
  std::vector<AutomationRule> rules_;
  std::string householdId_;
};

}  // namespace homestr
