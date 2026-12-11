#include "homestr/services/home_str.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <regex>
#include <unordered_set>
#include <utility>

#include <sodium.h>

namespace homestr {
namespace {

// Runs that may wait on delayed actions at once.
constexpr std::size_t MAX_WAITING_RUNS = 256;

std::optional<std::string> randomId() {
  if (sodium_init() < 0) {
    return std::nullopt;
  }
  std::array<unsigned char, 16> bytes{};
  randombytes_buf(bytes.data(), bytes.size());
  std::array<char, 33> id{};
  sodium_bin2hex(id.data(), id.size(), bytes.data(), bytes.size());
  return id.data();
}

bool hasConditionFields(const nlohmann::json& condition) {
  return condition.is_object() && condition.contains("deviceId") &&
         condition.at("deviceId").is_string() && condition.contains("attribute") &&
         condition.at("attribute").is_string() && condition.contains("equals");
}

std::string validateDeviceProperty(const nlohmann::json& comparison, const nlohmann::json& source) {
  if (!comparison.contains("attribute")) {
    return comparison.contains("equals") ? "select a property for the condition" : "";
  }
  if (!comparison.at("attribute").is_string()) {
    return "trigger attribute must be a string";
  }
  const std::string attribute = comparison.at("attribute").get<std::string>();
  const std::unordered_set<std::string> supported = {
      "powerOn", "status", "brightness", "color", "volume", "connected", "playbackState"};
  if (!supported.contains(attribute) || !source.contains(attribute)) {
    return "unsupported trigger property";
  }
  if (!comparison.contains("equals")) {
    return {};
  }
  const auto& expected = comparison.at("equals");
  if (attribute == "powerOn" || attribute == "connected") {
    return expected.is_boolean() ? "" : "condition must be true or false";
  }
  if (attribute == "brightness" || attribute == "volume") {
    return expected.is_number_integer() && expected >= 0 && expected <= 100
               ? ""
               : "condition must be a whole number from 0 to 100";
  }
  if (!expected.is_string()) {
    return "condition must be a string";
  }
  const auto value = expected.get<std::string>();
  if (attribute == "color") {
    return std::regex_match(value, std::regex{"^#[0-9a-fA-F]{6}$"})
               ? ""
               : "choose a valid condition color";
  }
  if (attribute == "status") {
    return value == "ONLINE" || value == "OFFLINE" || value == "ERROR" ? ""
                                                                       : "invalid device status";
  }
  return value == "PLAYING" || value == "PAUSED" || value == "STOPPED" ? ""
                                                                       : "invalid playback state";
}

std::string conditionSkipReason(const nlohmann::json& condition, const DeviceManager& devices) {
  if (condition.is_null()) {
    return {};
  }
  if (!hasConditionFields(condition)) {
    return "Condition configuration is invalid.";
  }
  const auto source = devices.state(condition.at("deviceId").get<std::string>());
  if (!source) {
    return "Condition source device was removed.";
  }
  if (source->at("status") != "ONLINE") {
    return "Condition source is unavailable.";
  }
  const auto property = source->find(condition.at("attribute").get<std::string>());
  if (property == source->end()) {
    return "Condition property is unavailable.";
  }
  return *property == condition.at("equals") ? "" : "Condition value did not match.";
}

}  // namespace

std::int64_t HomeStr::monotonicMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

HomeStr::HomeStr(std::unique_ptr<Database> database, Clock clock, MillisClock millis)
    : clock_(std::move(clock)),
      millis_(std::move(millis)),
      database_(std::move(database)),
      deviceManager_(*database_) {
  deviceManager_.setStateObserver([this](const nlohmann::json& before,
                                         const nlohmann::json& after) {
    const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
    if (after.value("driver", "") == "esphome" &&
        deviceManager_.state(after.at("id").get<std::string>()) != after) {
      return;
    }
    publish({{"type", "device_state"}, {"device", after}});
    handleEvent({"device_state", after.at("id").get<std::string>(), after, before, activeRunId_});
  });
}

bool HomeStr::start(const std::string& householdId) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  if (!database_->isConnected() && !database_->connect()) {
    return false;
  }
  const auto records = database_->listRules(householdId);
  if (!records) {
    return false;
  }
  database_->interruptRuleRuns(householdId);
  const std::lock_guard<std::mutex> lock(rulesMutex_);
  // Waiting actions are memory-only; their runs were just marked INCOMPLETE.
  waiting_.clear();
  waitingCount_ = 0;
  householdId_ = householdId;
  rules_.clear();
  nextRuns_.clear();
  lastSolarSearchDay_ = clock_() / 86400;
  for (const auto& record : *records) {
    rules_.push_back(record.toRule());
    if (record.enabled && record.triggerType == "SCHEDULE") {
      const auto next =
          Schedule::next(record.triggerPayload, std::max(clock_(), record.lastFiredAt.value_or(0)));
      if (next) {
        nextRuns_[record.id] = *next;
      }
    }
  }
  const auto loaded = deviceManager_.loadHousehold(householdId);
  if (!database_->recoverLightTimers(householdId, clock_())) {
    return false;
  }
  std::cout << "[hub] household " << householdId << ": " << loaded << " device(s) loaded; "
            << rules_.size() << " rule(s) loaded\n";
  return true;
}

CommandResult HomeStr::registerEcho(DeviceRecord& record) {
  {
    const std::lock_guard<std::mutex> lock(rulesMutex_);
    record.householdId = householdId_;
  }
  const auto result = deviceManager_.registerEcho(record);
  if (result.ok) {
    publishSnapshot();
  }
  return result;
}

CommandResult HomeStr::pairHueBridge(const std::string& bridgeId) {
  const auto result = deviceManager_.pairHueBridge(bridgeId);
  if (result.ok) {
    publishSnapshot();
  }
  return result;
}

RenameResult HomeStr::renameDevice(const std::string& deviceId, std::string_view name,
                                   const std::string& actorId) {
  const RenameResult result = deviceManager_.renameDevice(deviceId, name, actorId);
  if (result == RenameResult::Renamed) {
    if (const auto state = deviceManager_.state(deviceId); state) {
      publish({{"type", "device_state"}, {"device", *state}});
    }
  }
  return result;
}

bool HomeStr::removeDevice(const std::string& deviceId) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  if (!deviceManager_.unregisterDevice(deviceId)) {
    return false;
  }
  {
    const std::lock_guard<std::mutex> lock(rulesMutex_);
    for (AutomationRule& rule : rules_) {
      RuleRecord record = RuleRecord::fromRule(rule, householdId_);
      const auto before = record.actions.size();
      std::erase_if(record.actions,
                    [&deviceId](const RuleAction& action) { return action.deviceId == deviceId; });
      if (record.actions.size() != before) {
        rule = record.toRule();
      }
    }
  }
  publishSnapshot();
  return true;
}

std::vector<AutomationRule> HomeStr::rules() const {
  const std::lock_guard<std::mutex> lock(rulesMutex_);
  return rules_;
}

std::string HomeStr::validateTrigger(const AutomationRule& rule) const {
  const auto& trigger = rule.triggerPayload();
  if (!trigger.is_object()) {
    return "trigger must be an object";
  }
  if (rule.triggerType() == TriggerType::Manual) {
    return {};
  }
  if (rule.triggerType() == TriggerType::Schedule) {
    if (Schedule::valid(trigger)) {
      return {};
    }
    return trigger.contains("timer")
               ? "use a timer mode of once or interval and a length of 1 to 43200 minutes"
           : trigger.contains("solar")
               ? "use a valid solar event, offset, weekdays, coordinates and IANA timezone"
               : "use a valid five-field cron schedule and IANA timezone";
  }
  if (!trigger.contains("deviceId") || !trigger.at("deviceId").is_string()) {
    return "select a registered trigger device";
  }
  const auto source = deviceManager_.state(trigger.at("deviceId").get<std::string>());
  if (!source) {
    return "trigger device is not registered";
  }
  return validateDeviceProperty(trigger, *source);
}

RuleWriteResult HomeStr::addRule(AutomationRule rule) {
  return writeRule(std::move(rule), false);
}

RuleWriteResult HomeStr::updateRule(AutomationRule rule) {
  return writeRule(std::move(rule), true);
}

RuleWriteResult HomeStr::writeRule(AutomationRule rule, bool update) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  std::unique_lock<std::mutex> lock(rulesMutex_);
  const auto match = std::find_if(rules_.begin(), rules_.end(),
                                  [&](const auto& existing) { return existing.id() == rule.id(); });
  if (update && match == rules_.end()) {
    return {RuleWriteStatus::NotFound};
  }
  if (!update && match != rules_.end()) {
    return {RuleWriteStatus::Duplicate};
  }
  if (rule.triggerType() == TriggerType::Schedule) {
    // The hub owns a timer's start: keep it across edits that leave the timer alone.
    auto payload = rule.triggerPayload();
    Schedule::stampTimer(payload, update ? &match->triggerPayload() : nullptr, clock_());
    rule.setTriggerPayload(std::move(payload));
  }
  const auto error = validateTrigger(rule);
  if (!error.empty()) {
    return {RuleWriteStatus::InvalidTrigger, error};
  }
  const auto& condition = rule.condition();
  if (!condition.is_null()) {
    if (rule.triggerType() == TriggerType::Manual) {
      return {RuleWriteStatus::InvalidTrigger, "manual routines cannot have a condition"};
    }
    if (!hasConditionFields(condition)) {
      return {RuleWriteStatus::InvalidTrigger, "select a condition device, property and value"};
    }
    const auto source = deviceManager_.state(condition.at("deviceId").get<std::string>());
    if (!source) {
      return {RuleWriteStatus::InvalidTrigger, "condition device is not registered"};
    }
    const auto conditionError = validateDeviceProperty(condition, *source);
    if (!conditionError.empty()) {
      return {RuleWriteStatus::InvalidTrigger, conditionError};
    }
  }
  if (update) {
    for (const auto& action : rule.actions()) {
      if (action.command.empty() || !deviceManager_.state(action.deviceId)) {
        return {RuleWriteStatus::InvalidTrigger,
                "each action needs a command and a registered device"};
      }
    }
    if (!match->enabled()) {
      rule.disable();
    }
    rule.setLastFiredAt(match->lastFiredAt());
  }
  if (!database_->saveRule(RuleRecord::fromRule(rule, householdId_))) {
    return {RuleWriteStatus::StorageError};
  }
  nextRuns_.erase(rule.id());
  if (rule.enabled() && rule.triggerType() == TriggerType::Schedule) {
    const auto next =
        Schedule::next(rule.triggerPayload(), std::max(clock_(), rule.lastFiredAt().value_or(0)));
    if (next) {
      nextRuns_[rule.id()] = *next;
    }
  }
  auto saved = ruleJsonLocked(rule);
  if (update) {
    *match = std::move(rule);
  } else {
    rules_.push_back(std::move(rule));
  }
  lock.unlock();
  publishSnapshot();
  return {RuleWriteStatus::Saved, {}, std::move(saved)};
}

std::optional<nlohmann::json> HomeStr::deviceActivity(const std::string& deviceId) const {
  const std::lock_guard<std::mutex> lock(rulesMutex_);
  return database_->listDeviceActivity(householdId_, deviceId);
}

RuleWriteResult HomeStr::setRuleEnabled(const std::string& ruleId, bool enabled) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  {
    const std::lock_guard<std::mutex> lock(rulesMutex_);
    const auto match = std::find_if(rules_.begin(), rules_.end(),
                                    [&](const auto& rule) { return rule.id() == ruleId; });
    if (match == rules_.end()) {
      return {RuleWriteStatus::NotFound};
    }
    AutomationRule updated = *match;
    if (enabled) {
      updated.enable();
      if (updated.triggerType() == TriggerType::Schedule) {
        // Enabling starts a timer afresh, including one that is already enabled.
        auto payload = updated.triggerPayload();
        Schedule::stampTimer(payload, nullptr, clock_());
        updated.setTriggerPayload(std::move(payload));
      }
    } else {
      updated.disable();
    }
    if (!database_->saveRule(RuleRecord::fromRule(updated, householdId_))) {
      return {RuleWriteStatus::StorageError};
    }
    nextRuns_.erase(ruleId);
    if (enabled && updated.triggerType() == TriggerType::Schedule) {
      const auto next = Schedule::next(updated.triggerPayload(),
                                       std::max(clock_(), updated.lastFiredAt().value_or(0)));
      if (next) {
        nextRuns_[ruleId] = *next;
      }
    }
    *match = std::move(updated);
  }
  publishSnapshot();
  return {RuleWriteStatus::Saved};
}

RuleWriteResult HomeStr::removeRule(const std::string& ruleId) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  {
    const std::lock_guard<std::mutex> lock(rulesMutex_);
    const auto match = std::find_if(rules_.begin(), rules_.end(),
                                    [&](const auto& rule) { return rule.id() == ruleId; });
    if (match == rules_.end()) {
      return {RuleWriteStatus::NotFound};
    }
    if (!database_->deleteRule(householdId_, ruleId)) {
      return {RuleWriteStatus::StorageError};
    }
    nextRuns_.erase(ruleId);
    rules_.erase(match);
  }
  cancelWaiting(ruleId);
  publishSnapshot();
  return {RuleWriteStatus::Saved};
}

CommandResult HomeStr::sendCommand(const std::string& deviceId, const std::string& command,
                                   const nlohmann::json& params, const std::string& actorId) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  return deviceManager_.sendCommand(deviceId, command, params, actorId);
}

LightTimerWriteResult HomeStr::createLightTimer(const std::string& deviceId,
                                                const std::string& creatorId,
                                                std::int64_t durationSeconds) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  const auto device = deviceManager_.state(deviceId);
  if (!device) {
    return {LightTimerWriteStatus::NotFound};
  }
  if (device->at("type") != "light" || durationSeconds < 1 || durationSeconds > 86400) {
    return {LightTimerWriteStatus::Invalid};
  }
  const auto id = randomId();
  if (!id) {
    return {LightTimerWriteStatus::StorageError};
  }
  LightTimerRecord timer{*id, householdId_, deviceId, creatorId, clock_() + durationSeconds};
  const auto saved = database_->createLightTimer(timer);
  if (!saved) {
    return {LightTimerWriteStatus::StorageError};
  }
  if (!*saved) {
    return {LightTimerWriteStatus::Conflict};
  }
  publishSnapshot();
  return {LightTimerWriteStatus::Saved, std::move(timer)};
}

LightTimerWriteResult HomeStr::cancelLightTimer(const std::string& deviceId,
                                                const std::string& timerId,
                                                const std::string& userId, bool admin) {
  std::string householdId;
  {
    const std::lock_guard<std::mutex> lock(rulesMutex_);
    householdId = householdId_;
  }
  auto timers = database_->listLightTimers(householdId);
  if (!timers) {
    return {LightTimerWriteStatus::StorageError};
  }
  const auto timer = std::find_if(timers->begin(), timers->end(), [&](const auto& current) {
    return current.deviceId == deviceId && current.id == timerId;
  });
  if (timer == timers->end()) {
    return {LightTimerWriteStatus::NotFound};
  }
  if (!admin && timer->creatorId != userId) {
    return {LightTimerWriteStatus::Forbidden};
  }
  const auto cancelled =
      database_->transitionLightTimer(householdId, timerId, "PENDING", "CANCELLED");
  if (!cancelled) {
    return {LightTimerWriteStatus::StorageError};
  }
  if (!*cancelled) {
    return {LightTimerWriteStatus::Conflict};
  }
  timer->status = "CANCELLED";
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  publishSnapshot();
  return {LightTimerWriteStatus::Saved, std::move(*timer)};
}

std::vector<std::string> HomeStr::handleEvent(const TriggerEvent& event, RuleRunReport* report) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  eventQueue_.push_back(event);
  if (dispatching_) {
    return {};
  }
  dispatching_ = true;

  struct Reset {
    bool& active;
    std::deque<TriggerEvent>& queue;
    std::int64_t& activeRunId;

    ~Reset() {
      active = false;
      queue.clear();
      activeRunId = 0;
    }
  } reset{dispatching_, eventQueue_, activeRunId_};

  std::vector<std::string> fired;
  std::unordered_set<std::string> visited;
  std::size_t actions = 0;
  bool truncated = false;
  bool recorded = false;
  while (!eventQueue_.empty() && !truncated) {
    const auto current = eventQueue_.front();
    eventQueue_.pop_front();
    for (const auto& rule : rules()) {
      if (visited.contains(rule.id())) {
        continue;
      }
      bool matches = false;
      try {
        matches = rule.evaluate(current);
      } catch (const nlohmann::json::exception&) {
        std::cerr << "[rule] invalid stored trigger\n";
      }
      if (!matches) {
        continue;
      }
      if (visited.size() >= 64) {
        std::cerr << "[rule] chain rule limit reached\n";
        truncated = true;
        break;
      }
      visited.insert(rule.id());
      activeRunId_ = database_->startRuleRun(householdId_, rule, clock_(), current.parentRunId);
      const auto skipReason = conditionSkipReason(rule.condition(), deviceManager_);
      if (skipReason.empty()) {
        fired.push_back(rule.id());
      }
      WaitingRun run;
      run.ruleId = rule.id();
      run.ruleName = rule.name();
      run.runId = activeRunId_;
      run.status = skipReason.empty() ? "SUCCEEDED" : "SKIPPED";
      if (skipReason.empty()) {
        run.actions = rule.execute();
      }
      if (!advance(run, false, report, actions, truncated)) {
        if (waiting_.size() >= MAX_WAITING_RUNS) {
          std::cerr << "[rule] too many runs waiting on delayed actions\n";
          run.status = "TRUNCATED";
        } else {
          if (report) {
            report->pendingActions += run.actions.size() - run.next;
          }
          waiting_.push_back(std::move(run));
          waitingCount_ = waiting_.size();
          recorded = true;  // the run is visible as RUNNING
          activeRunId_ = 0;
          if (truncated) {
            break;
          }
          continue;
        }
      }
      if (run.runId != 0) {
        database_->finishRuleRun(householdId_, run.runId, run.status, run.outcomes, skipReason);
        recorded = true;
      }
      activeRunId_ = 0;
      if (truncated) {
        break;
      }
    }
  }
  if (report && truncated) {
    report->truncated = true;
  }
  if (recorded) {
    publishSnapshot();
  }
  return fired;
}

bool HomeStr::advance(WaitingRun& run, bool delayServed, RuleRunReport* report, std::size_t& budget,
                      bool& truncated) {
  while (run.next < run.actions.size()) {
    const auto& action = run.actions[run.next];
    if (action.delaySeconds > 0 && !delayServed) {
      run.dueAtMs = millis_() + std::int64_t{action.delaySeconds} * 1000;
      return false;
    }
    delayServed = false;
    if (++budget > 256) {
      std::cerr << "[rule] chain action limit reached\n";
      run.status = "TRUNCATED";
      truncated = true;
      run.next = run.actions.size();
      break;
    }
    // Events this command triggers link back to the run; nested dispatches reset it.
    activeRunId_ = run.runId;
    const auto result = deviceManager_.sendCommand(action.deviceId, action.command, action.params,
                                                   run.ruleId, "RULE");
    nlohmann::json outcome{{"ruleId", run.ruleId},
                           {"ruleName", run.ruleName},
                           {"deviceId", action.deviceId},
                           {"command", action.command},
                           {"succeeded", result.ok}};
    if (!result.ok) {
      run.status = "FAILED";
      outcome["error"] = result.error;
      std::cerr << "[rule " << run.ruleId << "] " << action.command << " on " << action.deviceId
                << " failed: " << result.error << '\n';
    }
    if (report) {
      report->actions.push_back(outcome);
    }
    run.outcomes.push_back(std::move(outcome));
    ++run.next;
  }
  return true;
}

void HomeStr::tickDeferred() {
  if (waitingCount_ == 0) {
    return;
  }
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  const auto now = millis_();
  std::vector<WaitingRun> due;
  for (auto run = waiting_.begin(); run != waiting_.end();) {
    if (run->dueAtMs <= now) {
      due.push_back(std::move(*run));
      run = waiting_.erase(run);
    } else {
      ++run;
    }
  }
  waitingCount_ = waiting_.size();
  for (auto& run : due) {
    std::size_t budget = 0;
    bool truncated = false;
    if (advance(run, true, nullptr, budget, truncated)) {
      if (run.runId != 0) {
        database_->finishRuleRun(householdId_, run.runId, run.status, run.outcomes, {});
      }
    } else {
      waiting_.push_back(std::move(run));
    }
  }
  activeRunId_ = 0;
  waitingCount_ = waiting_.size();
  if (!due.empty()) {
    publishSnapshot();
  }
}

void HomeStr::cancelWaiting(const std::string& ruleId) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  std::erase_if(waiting_, [&ruleId](const WaitingRun& run) { return run.ruleId == ruleId; });
  waitingCount_ = waiting_.size();
}

void HomeStr::tickSchedules(std::int64_t now) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  const std::int64_t minute = now - now % 60;
  std::vector<std::string> due;
  bool changed = false;
  {
    const std::lock_guard<std::mutex> lock(rulesMutex_);
    const auto utcDay = now / 86400;
    const bool searchAgain = utcDay != lastSolarSearchDay_;
    lastSolarSearchDay_ = utcDay;
    for (auto& rule : rules_) {
      const auto planned = nextRuns_.find(rule.id());
      if (!rule.enabled() || rule.triggerType() != TriggerType::Schedule) {
        continue;
      }
      const bool hasPlan = planned != nextRuns_.end();
      if (hasPlan ? planned->second > minute
                  : !(searchAgain && rule.triggerPayload().contains("solar"))) {
        continue;
      }
      const bool dueNow = hasPlan && planned->second == minute;
      const auto next =
          Schedule::next(rule.triggerPayload(), std::max(now, rule.lastFiredAt().value_or(0)));
      if (next) {
        nextRuns_[rule.id()] = *next;
      } else if (hasPlan) {
        nextRuns_.erase(planned);
      }
      changed |= hasPlan || next.has_value();
      if (dueNow && Schedule::due(rule.triggerPayload(), minute) &&
          database_->claimScheduledRun(householdId_, rule.id(), minute)) {
        rule.setLastFiredAt(minute);
        due.push_back(rule.id());
      }
    }
  }
  for (const auto& id : due) {
    handleEvent({"schedule", "", {{"ruleId", id}}});
  }
  if (changed) {
    publishSnapshot();
  }
  tickLightTimers(now);
}

void HomeStr::tickLightTimers(std::int64_t now) {
  const auto due = database_->listLightTimers(householdId_, now);
  if (!due) {
    return;
  }
  bool claimed = false;
  for (const auto& timer : *due) {
    if (!database_->transitionLightTimer(householdId_, timer.id, "PENDING", "CLAIMED")
             .value_or(false)) {
      continue;
    }
    claimed = true;
    const auto result = sendCommand(timer.deviceId, "turnOff", nlohmann::json::object(), "");
    database_->transitionLightTimer(householdId_, timer.id, "CLAIMED",
                                    result.ok ? "SUCCEEDED" : "FAILED");
  }
  if (claimed) {
    publishSnapshot();
  }
}

void HomeStr::setEventSink(EventSink sink) {
  const std::lock_guard<std::mutex> lock(sinkMutex_);
  eventSink_ = std::move(sink);
}

void HomeStr::publish(const nlohmann::json& event) {
  EventSink sink;
  {
    const std::lock_guard<std::mutex> lock(sinkMutex_);
    sink = eventSink_;
  }
  if (sink) {
    sink(event);
  }
}

std::optional<bool> HomeStr::saveRoom(const std::optional<std::string>& id, const std::string& name,
                                      const std::optional<std::string>& floor) {
  const auto roomId = id ? id : randomId();
  if (!roomId) {
    return std::nullopt;
  }
  const auto saved = database_->saveRoom({*roomId, householdId_, name, floor, {}}, !id);
  if (saved.value_or(false)) {
    publishSnapshot();
  }
  return saved;
}

std::optional<bool> HomeStr::removeRoom(const std::string& id) {
  const auto removed = database_->deleteRoom(householdId_, id);
  if (removed.value_or(false)) {
    publishSnapshot();
  }
  return removed;
}

std::optional<bool> HomeStr::assignDeviceRoom(const std::string& deviceId,
                                              const std::optional<std::string>& roomId) {
  const auto saved = database_->assignDeviceRoom(householdId_, deviceId, roomId);
  if (saved.value_or(false)) {
    publishSnapshot();
  }
  return saved;
}

nlohmann::json HomeStr::roomLayout() const {
  return {{"rooms", database_->listRooms(householdId_)}};
}

std::optional<nlohmann::json> HomeStr::turnOffLights(std::string_view group, bool byFloor,
                                                     const std::string& actorId) {
  const std::lock_guard<std::recursive_mutex> engine(engineMutex_);
  const auto rooms = database_->listRooms(householdId_);
  if (rooms.is_null()) {
    return std::nullopt;
  }
  auto results = nlohmann::json::array();
  for (const auto& room : rooms) {
    if (room.at(byFloor ? "floor" : "id") != group) {
      continue;
    }
    for (const auto& id : room.at("deviceIds")) {
      const auto& deviceId = id.get_ref<const std::string&>();
      const auto device = deviceManager_.state(deviceId);
      if (!device || device->at("type") != "light") {
        continue;
      }
      const auto result = sendCommand(deviceId, "turnOff", nlohmann::json::object(), actorId);
      auto& outcome = results.emplace_back(
          nlohmann::json{{"deviceId", deviceId}, {"name", device->at("name")}, {"ok", result.ok}});
      if (!result.ok) {
        outcome["error"] = result.error;
        // The command observer skips failed light commands, even when reachability changes.
        const auto updated = deviceManager_.state(deviceId);
        if (updated && updated != device) {
          publish({{"type", "device_state"}, {"device", *updated}});
        }
      }
    }
  }
  return results;
}

void HomeStr::publishSnapshot() {
  const std::lock_guard<std::mutex> lock(snapshotMutex_);
  publish({{"type", "snapshot"}, {"payload", dashboard()}});
}

nlohmann::json HomeStr::ruleJsonLocked(const AutomationRule& rule) const {
  auto result = rule.toJson();
  result["recentRuns"] = database_->listRuleRuns(householdId_, rule.id());
  if (rule.triggerType() == TriggerType::Schedule) {
    const auto next = nextRuns_.find(rule.id());
    result["nextRunAt"] = rule.enabled() && next != nextRuns_.end()
                              ? nlohmann::json(Schedule::format(next->second))
                              : nlohmann::json(nullptr);
  }
  return result;
}

nlohmann::json HomeStr::ruleJson(const AutomationRule& rule) const {
  const std::lock_guard<std::mutex> lock(rulesMutex_);
  return ruleJsonLocked(rule);
}

nlohmann::json HomeStr::dashboard() const {
  const std::lock_guard<std::mutex> lock(rulesMutex_);
  nlohmann::json rules = nlohmann::json::array();
  for (const auto& rule : rules_) {
    rules.push_back(ruleJsonLocked(rule));
  }
  nlohmann::json lightTimers = nullptr;
  if (const auto records = database_->listLightTimers(householdId_)) {
    lightTimers = nlohmann::json::array();
    for (const auto& timer : *records) {
      lightTimers.push_back(timer.toJson());
    }
  }
  return {{"householdId", householdId_},
          {"devices", deviceManager_.snapshot()},
          {"rules", std::move(rules)},
          {"rooms", database_->listRooms(householdId_)},
          {"lightTimers", std::move(lightTimers)}};
}

}  // namespace homestr
