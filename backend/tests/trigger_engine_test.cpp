#include <barrier>
#include <cstdlib>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

#include "homestr/services/home_str.hpp"
#include "homestr/services/schedule.hpp"

namespace homestr {
namespace {

TEST(ScheduleTest, ValidatesCronAndTimezoneWithoutChangingProcessTimezone) {
  EXPECT_TRUE(Schedule::valid({{"cron", "0 22 * * *"}, {"timezone", "America/Los_Angeles"}}));
  EXPECT_FALSE(Schedule::valid({{"cron", "bad"}}));
  EXPECT_FALSE(Schedule::valid({{"cron", "256 * * * *"}}));
  EXPECT_FALSE(Schedule::valid({{"cron", "*/0 * * * *"}}));
  EXPECT_FALSE(Schedule::valid({{"cron", "0 22 * * *"}, {"timezone", "Not/AZone"}}));
}

TEST(ScheduleTest, ConvertsLocalSchedulesAndHandlesDaylightSavingGapsAndRepeats) {
  const nlohmann::json gap = {{"cron", "30 2 * * *"}, {"timezone", "America/Los_Angeles"}};
  // March 8, 2026 has no 02:30 in Los Angeles: next is March 9 09:30 UTC.
  EXPECT_EQ(Schedule::next(gap, 1772956800), 1773048600);
  const nlohmann::json repeat = {{"cron", "30 1 * * *"}, {"timezone", "America/Los_Angeles"}};
  EXPECT_TRUE(Schedule::due(repeat, 1793521800));   // Nov 1 08:30 UTC, first 01:30
  EXPECT_FALSE(Schedule::due(repeat, 1793525400));  // Nov 1 09:30 UTC, repeated 01:30
  EXPECT_EQ(Schedule::next(repeat, 1793521800), 1793611800);
}

nlohmann::json porchSchedule() {
  return {{"timezone", "America/Los_Angeles"},
          {"solar",
           {{"event", "sunset"},
            {"offsetMinutes", -20},
            {"weekdays", {0, 6}},
            {"latitude", 34.0522},
            {"longitude", -118.2437}}}};
}

TEST(ScheduleTest, SolarTimesMatchLosAngelesBeforeAndAfterDaylightSaving) {
  auto trigger = porchSchedule();
  EXPECT_TRUE(Schedule::valid(trigger));
  const auto saturday = Schedule::next(trigger, 1772884800);
  ASSERT_TRUE(saturday);
  // USNO March 7 and 8, 2026 sunsets: 17:54 PST and 18:55 PDT, before the -20 offset.
  EXPECT_LE(std::abs(*saturday - 1772933640), 60);
  EXPECT_TRUE(Schedule::due(trigger, *saturday + 59));
  EXPECT_FALSE(Schedule::due(trigger, *saturday + 60));
  const auto sunday = Schedule::next(trigger, *saturday);
  ASSERT_TRUE(sunday);
  EXPECT_LE(std::abs(*sunday - 1773020100), 60);
  trigger["solar"]["event"] = "sunrise";
  trigger["solar"]["offsetMinutes"] = 0;
  const auto sunrise = Schedule::next(trigger, 1772884800);
  ASSERT_TRUE(sunrise);
  EXPECT_LE(std::abs(*sunrise - 1772892840), 60);  // March 7 06:14 PST
}

TEST(ScheduleTest, SolarWeekdaysUseTheLocalEventDateBeforeOffsetsAcrossMidnight) {
  auto trigger = porchSchedule();
  trigger["solar"]["weekdays"] = {6};
  trigger["solar"]["offsetMinutes"] = 480;
  const auto sunday = Schedule::next(trigger, 1772938800);
  ASSERT_TRUE(sunday);
  // Saturday sunset plus eight hours is Sunday 01:54 PST.
  EXPECT_LE(std::abs(*sunday - 1772963640), 60);
  EXPECT_TRUE(Schedule::due(trigger, *sunday));
  trigger["solar"]["event"] = "sunrise";
  trigger["solar"]["offsetMinutes"] = -420;
  const auto friday = Schedule::next(trigger, 1772860000);
  ASSERT_TRUE(friday);
  // Saturday sunrise minus seven hours is Friday 23:14 PST.
  EXPECT_LE(std::abs(*friday - 1772867640), 60);
}

TEST(ScheduleTest, SolarSchedulesSkipPolarDayAndCanHaveNoUpcomingEvent) {
  auto trigger = porchSchedule();
  trigger["timezone"] = "Europe/Oslo";
  auto& solar = trigger["solar"];
  solar["latitude"] = 69.6492;
  solar["longitude"] = 18.9553;
  solar["weekdays"] = {0, 1, 2, 3, 4, 5, 6};
  solar["offsetMinutes"] = 0;
  const auto next = Schedule::next(trigger, 1782000000);  // June 21 in Tromsø.
  ASSERT_TRUE(next);
  EXPECT_GT(*next, 1784505600);  // After July 20.
  EXPECT_LT(*next, 1785542400);  // Before August 1.

  solar["latitude"] = 90;
  solar["weekdays"] = {1};
  EXPECT_TRUE(Schedule::valid(trigger));
  EXPECT_FALSE(Schedule::next(trigger, 1767225600));
}

TEST(ScheduleTest, RejectsInvalidSolarSettings) {
  const auto valid = porchSchedule();
  const nlohmann::json invalid = {{"event", "noon"},
                                  {"latitude", 90.1},
                                  {"longitude", "-118"},
                                  {"offsetMinutes", 1.5},
                                  {"weekdays", {6, 6}}};
  for (const auto& [field, value] : invalid.items()) {
    auto trigger = valid;
    trigger["solar"][field] = value;
    EXPECT_FALSE(Schedule::valid(trigger)) << field;
  }
  auto trigger = valid;
  trigger.erase("timezone");
  EXPECT_FALSE(Schedule::valid(trigger));
  trigger = valid;
  trigger["cron"] = "0 22 * * *";
  EXPECT_FALSE(Schedule::valid(trigger));
}

nlohmann::json timerTrigger(const std::string& mode, int minutes, std::int64_t startedAt = 0) {
  nlohmann::json timer = {{"mode", mode}, {"minutes", minutes}};
  if (startedAt != 0) {
    timer["startedAt"] = startedAt;
  }
  return {{"timer", timer}};
}

TEST(ScheduleTest, IntervalTimersRunEveryPeriodFromTheirStart) {
  constexpr std::int64_t start = 1800000000;  // a whole minute
  const auto trigger = timerTrigger("interval", 30, start);
  EXPECT_TRUE(Schedule::valid(trigger));
  EXPECT_EQ(Schedule::next(trigger, start), start + 1800);
  EXPECT_EQ(Schedule::next(trigger, start + 1799), start + 1800);
  EXPECT_EQ(Schedule::next(trigger, start + 1800), start + 3600);
  EXPECT_EQ(Schedule::next(trigger, start + 5000), start + 5400);
  EXPECT_TRUE(Schedule::due(trigger, start + 1800));
  EXPECT_TRUE(Schedule::due(trigger, start + 3600));
  EXPECT_FALSE(Schedule::due(trigger, start));
  EXPECT_FALSE(Schedule::due(trigger, start + 1740));
  EXPECT_FALSE(Schedule::due(trigger, start + 1860));
}

TEST(ScheduleTest, TimersStartOnTheNextWholeMinute) {
  constexpr std::int64_t start = 1800000000;
  const auto trigger = timerTrigger("interval", 1, start + 10);
  EXPECT_EQ(Schedule::next(trigger, start), start + 120);
  EXPECT_FALSE(Schedule::due(trigger, start + 60));
  EXPECT_TRUE(Schedule::due(trigger, start + 120));
}

TEST(ScheduleTest, OnceTimersRunExactlyOnce) {
  constexpr std::int64_t start = 1800000000;
  const auto trigger = timerTrigger("once", 30, start);
  EXPECT_TRUE(Schedule::valid(trigger));
  EXPECT_EQ(Schedule::next(trigger, start), start + 1800);
  EXPECT_FALSE(Schedule::next(trigger, start + 1800));
  EXPECT_TRUE(Schedule::due(trigger, start + 1800));
  EXPECT_FALSE(Schedule::due(trigger, start + 3600));
  EXPECT_TRUE(Schedule::valid(trigger)) << "a finished timer is still a valid definition";
}

TEST(ScheduleTest, RejectsInvalidTimerSettings) {
  constexpr std::int64_t start = 1800000000;
  EXPECT_FALSE(Schedule::valid(timerTrigger("weekly", 30, start)));
  EXPECT_FALSE(Schedule::valid(timerTrigger("once", 0, start)));
  EXPECT_FALSE(Schedule::valid(timerTrigger("once", 43201, start)));
  EXPECT_TRUE(Schedule::valid(timerTrigger("once", 43200, start)));
  EXPECT_FALSE(Schedule::valid(timerTrigger("once", 30)));  // not started
  auto fractional = timerTrigger("once", 30, start);
  fractional["timer"]["minutes"] = 1.5;
  EXPECT_FALSE(Schedule::valid(fractional));
  for (const auto* extra : {"cron", "timezone"}) {
    auto trigger = timerTrigger("once", 30, start);
    trigger[extra] = "UTC";
    EXPECT_FALSE(Schedule::valid(trigger)) << extra;
  }
  auto solar = porchSchedule();
  solar["timer"] = timerTrigger("once", 30, start).at("timer");
  EXPECT_FALSE(Schedule::valid(solar));
  EXPECT_FALSE(Schedule::valid({{"timer", "soon"}}));
}

class TriggerEngineTest : public ::testing::Test {
 protected:
  void SetUp() override {
    auto database = std::make_unique<InMemoryDatabase>();
    database_ = database.get();
    hub_ = std::make_unique<HomeStr>(
        std::move(database), [this] { return now_; }, [this] { return nowMs_; });
    ASSERT_TRUE(hub_->start("home"));
    for (const auto* id : {"a", "b"}) {
      DeviceRecord device;
      device.id = id;
      device.householdId = "home";
      device.name = id;
      device.ipAddress = "127.0.0.1";
      device.deviceType = "light";
      device.status = "ONLINE";
      ASSERT_TRUE(hub_->devices().registerDevice(device));
    }
    hub_->setEventSink([this](const nlohmann::json& event) { events_.push_back(event); });
  }

  AutomationRule stateRule(std::string id, std::string source, bool expected, std::string target,
                           std::string command) {
    AutomationRule rule{std::move(id),
                        "State rule",
                        TriggerType::DeviceState,
                        {{"deviceId", source}, {"attribute", "powerOn"}, {"equals", expected}}};
    rule.addAction({std::move(target), std::move(command), nlohmann::json::object()});
    return rule;
  }

  std::int64_t now_ = 1800000000;  // divisible by 60
  std::int64_t nowMs_ = 1800000000000;
  InMemoryDatabase* database_ = nullptr;
  std::unique_ptr<HomeStr> hub_;
  std::vector<nlohmann::json> events_;
};

TEST_F(TriggerEngineTest, StateTransitionsFireAndNoOpsOrUnrelatedUpdatesDoNot) {
  ASSERT_TRUE(hub_->addRule(stateRule("r", "a", true, "b", "turnOn")));
  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  EXPECT_TRUE(hub_->devices().state("b")->at("powerOn").get<bool>());
  hub_->sendCommand("b", "turnOff", {}, "user");
  hub_->sendCommand("a", "turnOn", {}, "user");
  hub_->sendCommand("a", "setBrightness", {{"level", 10}}, "user");
  EXPECT_FALSE(hub_->devices().state("b")->at("powerOn").get<bool>());
  hub_->sendCommand("a", "turnOff", {}, "user");
  hub_->sendCommand("a", "turnOn", {}, "user");
  EXPECT_TRUE(hub_->devices().state("b")->at("powerOn").get<bool>());
}

TEST_F(TriggerEngineTest, TurnsOffCurrentRoomAndFloorLightsAndAuditsEachOutcome) {
  database_->addUser({"member", "Household member", "member@example.com", "", "user"});
  const auto addDevice = [&](const char* id, const char* type, const char* status) {
    DeviceRecord device;
    device.id = id;
    device.householdId = "home";
    device.name = id;
    device.ipAddress = "127.0.0.1";
    device.deviceType = type;
    device.status = status;
    device.powerOn = true;
    return hub_->devices().registerDevice(device);
  };
  ASSERT_TRUE(addDevice("Speaker", "speaker", "ONLINE"));
  ASSERT_TRUE(addDevice("Unreachable light", "light", "OFFLINE"));
  ASSERT_TRUE(addDevice("Unassigned light", "light", "ONLINE"));
  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "member").ok);
  ASSERT_TRUE(hub_->sendCommand("b", "turnOn", {}, "member").ok);

  ASSERT_EQ(database_->saveRoom({"kitchen", "home", "Kitchen", "Downstairs", {}}, true), true);
  ASSERT_EQ(database_->saveRoom({"hall", "home", "Hall", "Downstairs", {}}, true), true);
  ASSERT_EQ(database_->saveRoom({"bed", "home", "Bedroom", "Upstairs", {}}, true), true);
  ASSERT_EQ(hub_->assignDeviceRoom("a", "kitchen"), true);
  ASSERT_EQ(hub_->assignDeviceRoom("Speaker", "kitchen"), true);
  ASSERT_EQ(hub_->assignDeviceRoom("b", "bed"), true);

  EXPECT_EQ(hub_->turnOffLights("hall", false, "member"), nlohmann::json::array());
  const auto kitchen = hub_->turnOffLights("kitchen", false, "member");
  ASSERT_TRUE(kitchen);
  ASSERT_EQ(kitchen->size(), 1u);
  EXPECT_EQ(kitchen->at(0).at("deviceId"), "a");
  EXPECT_EQ(kitchen->at(0).at("ok"), true);
  EXPECT_EQ(hub_->devices().state("a")->at("powerOn"), false);
  EXPECT_EQ(hub_->devices().state("Speaker")->at("powerOn"), true);

  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "member").ok);
  ASSERT_EQ(hub_->assignDeviceRoom("Unreachable light", "hall"), true);
  const auto downstairs = hub_->turnOffLights("Downstairs", true, "member");
  ASSERT_TRUE(downstairs);
  ASSERT_EQ(downstairs->size(), 2u);
  for (const auto& outcome : *downstairs) {
    const auto id = outcome.at("deviceId").get<std::string>();
    const auto failed = id == "Unreachable light";
    EXPECT_EQ(outcome.at("ok"), !failed);
    EXPECT_EQ(outcome.at("name"), id);
    if (failed) {
      EXPECT_EQ(outcome.at("error"), "device unreachable");
    }
    const auto activity = hub_->deviceActivity(id);
    ASSERT_TRUE(activity);
    EXPECT_EQ(activity->at(0).at("actorName"), "Household member");
    EXPECT_EQ(activity->at(0).at("command"), "turnOff");
    EXPECT_EQ(activity->at(0).at("succeeded"), !failed);
  }
  EXPECT_EQ(hub_->devices().state("a")->at("powerOn"), false);
  EXPECT_EQ(hub_->devices().state("b")->at("powerOn"), true);
  EXPECT_EQ(hub_->devices().state("Unassigned light")->at("powerOn"), true);
  EXPECT_EQ(hub_->devices().state("Unreachable light")->at("powerOn"), true);
  EXPECT_TRUE(hub_->deviceActivity("Speaker")->empty());
}

TEST_F(TriggerEngineTest, ConditionalScheduleSkipsOnceAndUsesLatestStateAtNextOccurrence) {
  now_ = 1767304740;  // January 1, 2026 at 21:59 UTC.
  const nlohmann::json condition = {{"deviceId", "a"}, {"attribute", "powerOn"}, {"equals", true}};
  AutomationRule rule{
      "bedtime", "Hallway bedtime", TriggerType::Schedule, {{"cron", "0 22 * * *"}}, condition};
  rule.addAction({"a", "turnOff", {}});
  rule.addAction({"b", "turnOn", {}});
  ASSERT_TRUE(hub_->addRule(rule));
  ASSERT_TRUE(hub_->start("home"));
  EXPECT_EQ(hub_->rules().front().toJson().at("condition"), condition);

  now_ += 60;
  hub_->tickSchedules(now_);
  auto runs = database_->listRuleRuns("home", "bedtime");
  ASSERT_EQ(runs.size(), 1U);
  EXPECT_EQ(runs[0].at("status"), "SKIPPED");
  EXPECT_EQ(runs[0].at("skipReason"), "Condition value did not match.");
  EXPECT_TRUE(runs[0].at("actions").empty());
  EXPECT_EQ(hub_->rules().front().lastFiredAt(), now_);
  EXPECT_EQ(hub_->ruleJson(hub_->rules().front()).at("nextRunAt"), Schedule::format(now_ + 86400));

  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->listRuleRuns("home", "bedtime").size(), 1U);
  EXPECT_EQ(hub_->devices().state("b")->at("powerOn"), false);

  now_ += 86400;
  hub_->tickSchedules(now_);
  runs = database_->listRuleRuns("home", "bedtime");
  ASSERT_EQ(runs.size(), 2U);
  EXPECT_EQ(runs[0].at("status"), "SUCCEEDED");
  EXPECT_EQ(runs[0].at("actions").size(), 2U);
  EXPECT_EQ(hub_->devices().state("a")->at("powerOn"), false);
  EXPECT_EQ(hub_->devices().state("b")->at("powerOn"), true);
}

TEST_F(TriggerEngineTest, ConditionalStateTriggerSkipsUnavailableAndRemovedSources) {
  DeviceRecord source;
  source.id = "source";
  source.householdId = "home";
  source.name = "Condition source";
  source.ipAddress = "127.0.0.1";
  source.deviceType = "light";
  source.status = "OFFLINE";
  ASSERT_TRUE(hub_->devices().registerDevice(source));
  const nlohmann::json trigger = {{"deviceId", "a"}, {"attribute", "powerOn"}, {"equals", true}};
  const nlohmann::json condition = {
      {"deviceId", "source"}, {"attribute", "powerOn"}, {"equals", false}};
  AutomationRule rule{"conditional", "Conditional", TriggerType::DeviceState, trigger, condition};
  rule.addAction({"b", "turnOn", {}});
  ASSERT_TRUE(hub_->addRule(rule));
  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  auto runs = database_->listRuleRuns("home", "conditional");
  ASSERT_EQ(runs.size(), 1U);
  EXPECT_EQ(runs[0].at("status"), "SKIPPED");
  EXPECT_EQ(runs[0].at("skipReason"), "Condition source is unavailable.");

  ASSERT_TRUE(hub_->removeDevice("source"));
  ASSERT_TRUE(hub_->start("home"));
  EXPECT_EQ(hub_->rules().front().toJson().at("condition"), condition);
  ASSERT_TRUE(hub_->sendCommand("a", "turnOff", {}, "user").ok);
  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  runs = database_->listRuleRuns("home", "conditional");
  ASSERT_EQ(runs.size(), 2U);
  EXPECT_EQ(runs[0].at("status"), "SKIPPED");
  EXPECT_EQ(runs[0].at("skipReason"), "Condition source device was removed.");
  EXPECT_EQ(hub_->devices().state("b")->at("powerOn"), false);

  ASSERT_TRUE(hub_->updateRule(stateRule("conditional", "a", true, "b", "turnOn")));
  ASSERT_TRUE(hub_->sendCommand("a", "turnOff", {}, "user").ok);
  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  EXPECT_EQ(hub_->devices().state("b")->at("powerOn"), true);
}

TEST_F(TriggerEngineTest, ValidatesConditionShapeDevicePropertyAndType) {
  const nlohmann::json schedule = {{"cron", "0 22 * * *"}};
  const nlohmann::json condition = {{"deviceId", "a"}, {"attribute", "powerOn"}, {"equals", true}};
  EXPECT_FALSE(
      hub_->addRule({"r", "Manual", TriggerType::Manual, nlohmann::json::object(), condition}));
  EXPECT_FALSE(
      hub_->addRule({"r", "Schedule", TriggerType::Schedule, schedule, nlohmann::json::array()}));
  EXPECT_FALSE(hub_->addRule({"r",
                              "Schedule",
                              TriggerType::Schedule,
                              schedule,
                              {{"deviceId", "a"}, {"attribute", "powerOn"}}}));
  const nlohmann::json invalid = {
      {"deviceId", "missing"}, {"attribute", "volume"}, {"equals", "true"}};
  for (const auto& [field, value] : invalid.items()) {
    auto badCondition = condition;
    badCondition[field] = value;
    EXPECT_FALSE(hub_->addRule({"r", "Schedule", TriggerType::Schedule, schedule, badCondition}))
        << field;
  }
  EXPECT_TRUE(hub_->addRule({"r", "Legacy", TriggerType::Schedule, schedule}));
}

TEST_F(TriggerEngineTest, LightTimerSurvivesRestartAndDispatchesOnce) {
  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  EXPECT_EQ(hub_->createLightTimer("a", "user", 0).status, LightTimerWriteStatus::Invalid);
  const auto timer = hub_->createLightTimer("a", "user", 60);
  ASSERT_EQ(timer.status, LightTimerWriteStatus::Saved);
  EXPECT_EQ(timer.timer.deadline, now_ + 60);
  EXPECT_EQ(hub_->createLightTimer("a", "other", 1).status, LightTimerWriteStatus::Conflict);
  now_ += 30;
  ASSERT_TRUE(hub_->start("home"));
  hub_->tickSchedules(now_);
  EXPECT_TRUE(hub_->devices().state("a")->at("powerOn").get<bool>());
  now_ += 30;
  hub_->tickSchedules(now_);
  hub_->tickSchedules(now_ + 1);
  EXPECT_FALSE(hub_->devices().state("a")->at("powerOn").get<bool>());
  EXPECT_EQ(hub_->dashboard().at("lightTimers").at(0).at("status"), "SUCCEEDED");
  EXPECT_EQ(database_->event_count(), 2U);
}

TEST_F(TriggerEngineTest, StartupMarksMissedAndClaimedLightTimersWithoutDispatching) {
  ASSERT_EQ(hub_->createLightTimer("a", "user", 1).status, LightTimerWriteStatus::Saved);
  const auto claimed = hub_->createLightTimer("b", "user", 1);
  ASSERT_EQ(claimed.status, LightTimerWriteStatus::Saved);
  ASSERT_EQ(database_->transitionLightTimer("home", claimed.timer.id, "PENDING", "CLAIMED"), true);
  now_ += 1;
  ASSERT_TRUE(hub_->start("home"));
  hub_->tickSchedules(now_);
  const auto timers = hub_->dashboard().at("lightTimers");
  ASSERT_EQ(timers.size(), 2U);
  for (const auto& timer : timers) {
    EXPECT_EQ(timer.at("status"), timer.at("deviceId") == "a" ? "MISSED" : "UNKNOWN");
  }
  EXPECT_EQ(database_->event_count(), 0U);
}

TEST_F(TriggerEngineTest, LightTimerCancellationChecksCreatorAndRejectsStaleIds) {
  const auto first = hub_->createLightTimer("a", "creator", 60);
  ASSERT_EQ(first.status, LightTimerWriteStatus::Saved);
  EXPECT_EQ(hub_->cancelLightTimer("a", first.timer.id, "other", false).status,
            LightTimerWriteStatus::Forbidden);
  EXPECT_EQ(hub_->cancelLightTimer("a", first.timer.id, "admin", true).status,
            LightTimerWriteStatus::Saved);
  hub_->tickSchedules(now_ + 60);
  EXPECT_EQ(database_->event_count(), 0U);
  EXPECT_EQ(hub_->createLightTimer("a", "creator", 60).status, LightTimerWriteStatus::Saved);
  EXPECT_EQ(hub_->cancelLightTimer("a", first.timer.id, "creator", false).status,
            LightTimerWriteStatus::NotFound);
}

TEST_F(TriggerEngineTest, LightTimerCancellationRacingClaimEitherCancelsOrDispatchesOnce) {
  const auto timer = hub_->createLightTimer("a", "creator", 1);
  ASSERT_EQ(timer.status, LightTimerWriteStatus::Saved);
  std::barrier start(2);
  std::jthread scheduler([&] {
    start.arrive_and_wait();
    hub_->tickSchedules(now_ + 1);
  });
  start.arrive_and_wait();
  const auto cancel = hub_->cancelLightTimer("a", timer.timer.id, "creator", false);
  scheduler.join();
  const bool cancelled = cancel.status == LightTimerWriteStatus::Saved;
  EXPECT_EQ(cancel.status,
            cancelled ? LightTimerWriteStatus::Saved : LightTimerWriteStatus::Conflict);
  EXPECT_EQ(hub_->dashboard().at("lightTimers").at(0).at("status"),
            cancelled ? "CANCELLED" : "SUCCEEDED");
  EXPECT_EQ(database_->event_count(), cancelled ? 0U : 1U);
}

TEST_F(TriggerEngineTest, DisabledAndFailedCommandsDoNotFireRules) {
  ASSERT_TRUE(hub_->addRule(stateRule("r", "a", true, "b", "turnOn")));
  ASSERT_TRUE(hub_->setRuleEnabled("r", false));
  hub_->sendCommand("a", "turnOn", {}, "user");
  EXPECT_FALSE(hub_->devices().state("b")->at("powerOn").get<bool>());
  EXPECT_FALSE(hub_->sendCommand("a", "unsupported", {}, "user").ok);
}

TEST_F(TriggerEngineTest, CircularChainsTerminateAndIndependentChangesCanFireAgain) {
  ASSERT_TRUE(hub_->addRule(stateRule("on", "a", true, "a", "turnOff")));
  ASSERT_TRUE(hub_->addRule(stateRule("off", "a", false, "a", "turnOn")));
  hub_->sendCommand("a", "turnOn", {}, "user");
  EXPECT_EQ(database_->event_count(), 3U);
  hub_->sendCommand("a", "turnOff", {}, "user");
  EXPECT_EQ(database_->event_count(), 6U);
}

TEST_F(TriggerEngineTest, SchedulesFireOncePersistTheirClaimAndSkipMissedMinutes) {
  AutomationRule rule{"scheduled", "Every minute", TriggerType::Schedule, {{"cron", "* * * * *"}}};
  rule.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(rule));
  EXPECT_TRUE(hub_->ruleJson(rule).at("nextRunAt").is_string());
  now_ += 60;
  hub_->tickSchedules(now_);
  EXPECT_TRUE(hub_->devices().state("a")->at("powerOn").get<bool>());
  EXPECT_EQ(database_->event_count(), 1U);
  hub_->tickSchedules(now_ + 1);
  EXPECT_EQ(database_->event_count(), 1U);
  ASSERT_TRUE(hub_->start("home"));
  hub_->tickSchedules(now_ + 2);
  EXPECT_EQ(database_->event_count(), 1U);
  EXPECT_EQ(database_->listRules("home")->front().lastFiredAt, now_);
  now_ += 180;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 1U);  // skip missed planned minute
  now_ += 60;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 2U);
  ASSERT_TRUE(hub_->setRuleEnabled("scheduled", false));
  EXPECT_TRUE(hub_->ruleJson(hub_->rules().front()).at("nextRunAt").is_null());
}

TEST_F(TriggerEngineTest, IntervalTimersStartWhenSavedAndRepeat) {
  // The hub stamps the start itself and ignores one sent by the client.
  AutomationRule rule{"every-two", "Every two minutes", TriggerType::Schedule,
                      timerTrigger("interval", 2, 5)};
  rule.addAction({"a", "turnOn", nlohmann::json::object()});
  const auto saved = hub_->addRule(rule);
  ASSERT_TRUE(saved);
  EXPECT_EQ(saved.rule.at("trigger").at("timer").at("startedAt"), now_);
  EXPECT_EQ(saved.rule.at("nextRunAt"), Schedule::format(now_ + 120));

  now_ += 60;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 0U);
  now_ += 60;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 1U);
  hub_->tickSchedules(now_ + 1);
  EXPECT_EQ(database_->event_count(), 1U);
  EXPECT_EQ(hub_->dashboard().at("rules").at(0).at("nextRunAt"), Schedule::format(now_ + 120));
  now_ += 120;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 2U);
}

TEST_F(TriggerEngineTest, OnceTimersRunOnceThenWaitForARestart) {
  AutomationRule rule{"once", "Once", TriggerType::Schedule, timerTrigger("once", 1)};
  rule.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(rule));
  const auto started = now_;

  now_ += 60;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 1U);
  now_ += 600;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 1U);
  EXPECT_TRUE(hub_->dashboard().at("rules").at(0).at("nextRunAt").is_null());
  ASSERT_TRUE(hub_->start("home"));  // a restart does not replay it
  hub_->tickSchedules(now_ + 60);
  EXPECT_EQ(database_->event_count(), 1U);

  // Enabling an already-enabled rule restarts its timer.
  ASSERT_TRUE(hub_->setRuleEnabled("once", true));
  const auto restartedDashboard = hub_->dashboard();
  const auto& restarted = restartedDashboard.at("rules").at(0);
  EXPECT_GT(restarted.at("trigger").at("timer").at("startedAt").get<std::int64_t>(), started);
  EXPECT_EQ(restarted.at("nextRunAt"), Schedule::format(now_ + 60));
  now_ += 60;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 2U);
  EXPECT_TRUE(hub_->dashboard().at("rules").at(0).at("nextRunAt").is_null());
}

TEST_F(TriggerEngineTest, EditingKeepsTheTimerRunningUnlessItsSettingsChange) {
  AutomationRule rule{"t", "Timer", TriggerType::Schedule, timerTrigger("interval", 10)};
  rule.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(rule));
  const auto started = now_;

  now_ += 120;
  AutomationRule renamed{"t", "Renamed", TriggerType::Schedule, timerTrigger("interval", 10)};
  renamed.addAction(rule.actions().front());
  const auto kept = hub_->updateRule(renamed);
  ASSERT_TRUE(kept);
  EXPECT_EQ(kept.rule.at("trigger").at("timer").at("startedAt"), started);
  EXPECT_EQ(kept.rule.at("nextRunAt"), Schedule::format(started + 600));

  AutomationRule longer{"t", "Renamed", TriggerType::Schedule, timerTrigger("interval", 20)};
  longer.addAction(rule.actions().front());
  const auto changed = hub_->updateRule(longer);
  ASSERT_TRUE(changed);
  EXPECT_EQ(changed.rule.at("trigger").at("timer").at("startedAt"), now_);
  EXPECT_EQ(changed.rule.at("nextRunAt"), Schedule::format(now_ + 1200));
}

TEST_F(TriggerEngineTest, DisabledTimersStartWhenTheyAreEnabled) {
  AutomationRule rule{"t", "Timer", TriggerType::Schedule, timerTrigger("interval", 10)};
  rule.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(rule));
  ASSERT_TRUE(hub_->setRuleEnabled("t", false));
  EXPECT_TRUE(hub_->dashboard().at("rules").at(0).at("nextRunAt").is_null());

  now_ += 3600;
  ASSERT_TRUE(hub_->setRuleEnabled("t", true));
  const auto enabledDashboard = hub_->dashboard();
  const auto& enabled = enabledDashboard.at("rules").at(0);
  EXPECT_EQ(enabled.at("trigger").at("timer").at("startedAt"), now_);
  EXPECT_EQ(enabled.at("nextRunAt"), Schedule::format(now_ + 600));
}

TEST_F(TriggerEngineTest, RejectsAnInvalidTimerWhenSaving) {
  AutomationRule rule{"bad", "Bad", TriggerType::Schedule, timerTrigger("hourly", 5)};
  const auto result = hub_->addRule(rule);
  EXPECT_EQ(result.status, RuleWriteStatus::InvalidTrigger);
  EXPECT_FALSE(result.error.empty());
  EXPECT_TRUE(hub_->rules().empty());
}

class DelayedActionsTest : public TriggerEngineTest {
 protected:
  static RuleAction brightness(int level, int delaySeconds = 0, std::string device = "a") {
    return {std::move(device), "setBrightness", {{"level", level}}, delaySeconds};
  }

  AutomationRule manualRule(std::vector<RuleAction> actions, std::string id = "show") {
    AutomationRule rule{std::move(id), "Light show", TriggerType::Manual, nlohmann::json::object()};
    for (auto& action : actions) {
      rule.addAction(std::move(action));
    }
    return rule;
  }

  RuleRunReport run(const AutomationRule& rule) {
    RuleRunReport report;
    hub_->handleEvent({"manual", "", {{"ruleId", rule.id()}}}, &report);
    return report;
  }

  void advanceMs(std::int64_t milliseconds) {
    nowMs_ += milliseconds;
    hub_->tickDeferred();
  }

  int level(const std::string& device = "a") const {
    return hub_->devices().state(device)->at("brightness").get<int>();
  }

  nlohmann::json latestRun(const AutomationRule& rule) const {
    return hub_->ruleJson(rule).at("recentRuns").at(0);
  }
};

TEST_F(DelayedActionsTest, RunsEachActionAfterItsDelayFromTheFormerOne) {
  const auto rule = manualRule({brightness(10), brightness(60, 2), brightness(90, 2)});
  ASSERT_TRUE(hub_->addRule(rule));

  const auto report = run(rule);
  EXPECT_EQ(report.actions.size(), 1U);
  EXPECT_EQ(report.pendingActions, 2U);
  EXPECT_EQ(level(), 10);
  EXPECT_EQ(latestRun(rule).at("status"), "RUNNING");

  advanceMs(1999);
  EXPECT_EQ(level(), 10);
  advanceMs(1);
  EXPECT_EQ(level(), 60);
  EXPECT_EQ(latestRun(rule).at("status"), "RUNNING");
  advanceMs(1999);
  EXPECT_EQ(level(), 60);
  advanceMs(1);
  EXPECT_EQ(level(), 90);

  const auto finished = latestRun(rule);
  EXPECT_EQ(finished.at("status"), "SUCCEEDED");
  ASSERT_EQ(finished.at("actions").size(), 3U);
  for (const auto& outcome : finished.at("actions")) {
    EXPECT_TRUE(outcome.at("succeeded"));
  }
  advanceMs(10000);
  EXPECT_EQ(database_->event_count(), 3U);
}

TEST_F(DelayedActionsTest, ALateTickShiftsTheLaterDelaysInsteadOfBunchingThem) {
  const auto rule = manualRule({brightness(10), brightness(60, 2), brightness(90, 2)});
  ASSERT_TRUE(hub_->addRule(rule));
  run(rule);

  advanceMs(3500);  // the hub was busy: the second action runs 1.5 s late
  EXPECT_EQ(level(), 60);
  advanceMs(1999);
  EXPECT_EQ(level(), 60);
  advanceMs(1);
  EXPECT_EQ(level(), 90);
}

TEST_F(DelayedActionsTest, TheFirstActionsDelayCountsFromTheStartOfTheRun) {
  const auto rule = manualRule({brightness(40, 3)});
  ASSERT_TRUE(hub_->addRule(rule));

  const auto report = run(rule);
  EXPECT_TRUE(report.actions.empty());
  EXPECT_EQ(report.pendingActions, 1U);
  EXPECT_EQ(level(), 100);  // the light's initial brightness
  advanceMs(2999);
  EXPECT_EQ(level(), 100);
  advanceMs(1);
  EXPECT_EQ(level(), 40);
  EXPECT_EQ(latestRun(rule).at("status"), "SUCCEEDED");
}

TEST_F(DelayedActionsTest, ActionsWithoutADelayFollowTheDelayedOneTogether) {
  const auto rule = manualRule({brightness(10, 1), brightness(20), brightness(30, 0, "b")});
  ASSERT_TRUE(hub_->addRule(rule));

  run(rule);
  advanceMs(1000);
  EXPECT_EQ(level("a"), 20);
  EXPECT_EQ(level("b"), 30);
  EXPECT_EQ(latestRun(rule).at("actions").size(), 3U);
}

TEST_F(DelayedActionsTest, AFailedDelayedActionIsRecordedAndTheSequenceContinues) {
  const auto rule = manualRule({brightness(10), {"a", "unsupported", {}, 1}, brightness(70, 1)});
  ASSERT_TRUE(hub_->addRule(rule));

  run(rule);
  advanceMs(1000);
  advanceMs(1000);
  const auto finished = latestRun(rule);
  EXPECT_EQ(finished.at("status"), "FAILED");
  ASSERT_EQ(finished.at("actions").size(), 3U);
  EXPECT_TRUE(finished.at("actions").at(0).at("succeeded"));
  EXPECT_FALSE(finished.at("actions").at(1).at("succeeded"));
  EXPECT_TRUE(finished.at("actions").at(2).at("succeeded"));
  EXPECT_EQ(level(), 70);
}

TEST_F(DelayedActionsTest, ARemovedDeviceFailsItsActionWithoutStoppingTheRun) {
  const auto rule = manualRule({brightness(10, 1, "b"), brightness(55, 1)});
  ASSERT_TRUE(hub_->addRule(rule));
  run(rule);

  ASSERT_TRUE(hub_->removeDevice("b"));  // also trims the routine's saved actions
  advanceMs(1000);
  advanceMs(1000);
  EXPECT_EQ(level(), 55);
  EXPECT_EQ(latestRun(rule).at("status"), "FAILED");
}

TEST_F(DelayedActionsTest, DeletingTheRoutineCancelsWaitingActionsButDisablingDoesNot) {
  const auto cancelled = manualRule({brightness(10, 1)}, "cancelled");
  const auto finishing = manualRule({brightness(20, 1, "b")}, "finishing");
  ASSERT_TRUE(hub_->addRule(cancelled));
  ASSERT_TRUE(hub_->addRule(finishing));
  run(cancelled);
  run(finishing);

  ASSERT_TRUE(hub_->removeRule("cancelled"));
  ASSERT_TRUE(hub_->setRuleEnabled("finishing", false));
  advanceMs(1000);
  EXPECT_EQ(level("a"), 100);
  EXPECT_EQ(level("b"), 20);
}

TEST_F(DelayedActionsTest, ARunUsesTheActionsItStartedWithEvenIfTheRoutineIsEdited) {
  const auto rule = manualRule({brightness(10), brightness(60, 2)});
  ASSERT_TRUE(hub_->addRule(rule));
  run(rule);

  ASSERT_TRUE(hub_->updateRule(manualRule({brightness(5)})));
  advanceMs(2000);
  EXPECT_EQ(level(), 60);
}

TEST_F(DelayedActionsTest, ARestartDropsWaitingActionsAndMarksTheRunIncomplete) {
  const auto rule = manualRule({brightness(10), brightness(60, 2)});
  ASSERT_TRUE(hub_->addRule(rule));
  run(rule);

  ASSERT_TRUE(hub_->start("home"));
  EXPECT_EQ(latestRun(rule).at("status"), "INCOMPLETE");
  advanceMs(5000);
  EXPECT_EQ(level(), 10);
}

TEST_F(DelayedActionsTest, ALaterTriggerStartsAnIndependentRun) {
  const auto rule = manualRule({brightness(10), brightness(60, 3)});
  ASSERT_TRUE(hub_->addRule(rule));
  run(rule);
  advanceMs(2000);
  run(rule);  // the first run is still waiting
  advanceMs(1000);
  EXPECT_EQ(level(), 60);
  advanceMs(2000);
  EXPECT_EQ(database_->event_count(), 4U);
  EXPECT_EQ(latestRun(rule).at("status"), "SUCCEEDED");
}

TEST_F(DelayedActionsTest, LimitsHowManyRunsMayWait) {
  const auto rule = manualRule({brightness(10, 1)});
  ASSERT_TRUE(hub_->addRule(rule));
  for (int i = 0; i < 256; ++i) {
    EXPECT_FALSE(run(rule).truncated);
  }
  const auto rejected = run(rule);
  EXPECT_TRUE(rejected.truncated);
  EXPECT_EQ(rejected.pendingActions, 0U);
  EXPECT_EQ(latestRun(rule).at("status"), "TRUNCATED");
  advanceMs(1000);
  EXPECT_EQ(database_->event_count(), 256U);
}

TEST_F(DelayedActionsTest, DelaysDoNotRestartAStateTriggerChain) {
  AutomationRule on{"on",
                    "Turn back off",
                    TriggerType::DeviceState,
                    {{"deviceId", "a"}, {"attribute", "powerOn"}, {"equals", true}}};
  on.addAction({"a", "turnOff", {}, 1});
  AutomationRule off{"off",
                     "Turn back on",
                     TriggerType::DeviceState,
                     {{"deviceId", "a"}, {"attribute", "powerOn"}, {"equals", false}}};
  off.addAction({"a", "turnOn", {}, 1});
  ASSERT_TRUE(hub_->addRule(on));
  ASSERT_TRUE(hub_->addRule(off));

  ASSERT_TRUE(hub_->sendCommand("a", "turnOn", {}, "user").ok);
  advanceMs(1000);
  EXPECT_FALSE(hub_->devices().state("a")->at("powerOn").get<bool>());
  advanceMs(1000);
  EXPECT_TRUE(hub_->devices().state("a")->at("powerOn").get<bool>());
  advanceMs(1000);
  EXPECT_TRUE(hub_->devices().state("a")->at("powerOn").get<bool>());
  EXPECT_EQ(database_->event_count(), 3U);
}

TEST_F(DelayedActionsTest, ResumedActionsShareTheRootActionBudget) {
  std::vector<RuleAction> actions(255, brightness(10));
  actions.push_back(brightness(20, 1));
  actions.push_back(brightness(90));
  const auto rule = manualRule(std::move(actions));
  ASSERT_TRUE(hub_->addRule(rule));

  EXPECT_EQ(run(rule).pendingActions, 2U);
  advanceMs(1000);
  EXPECT_EQ(level(), 20);
  const auto finished = latestRun(rule);
  EXPECT_EQ(finished.at("status"), "TRUNCATED");
  EXPECT_EQ(finished.at("actions").size(), 256U);
}

TEST_F(DelayedActionsTest, RulesTriggeredByADelayedActionLinkToTheWaitingRun) {
  const auto rule = manualRule({brightness(10), {"a", "turnOn", {}, 1}});
  ASSERT_TRUE(hub_->addRule(rule));
  ASSERT_TRUE(hub_->sendCommand("a", "turnOff", {}, "user").ok);
  auto follow = stateRule("follow", "a", true, "b", "turnOn");
  ASSERT_TRUE(hub_->addRule(follow));

  run(rule);
  EXPECT_FALSE(hub_->devices().state("b")->at("powerOn").get<bool>());
  advanceMs(1000);
  EXPECT_TRUE(hub_->devices().state("b")->at("powerOn").get<bool>());
  const auto child = latestRun(follow);
  EXPECT_EQ(child.at("parentRunId"), latestRun(rule).at("id"));
}

TEST_F(TriggerEngineTest, ReplansSolarEditsAndResumesWithDurableClaims) {
  now_ = 1772884800;
  auto trigger = porchSchedule();
  AutomationRule rule{"solar", "Porch light", TriggerType::Schedule, trigger};
  rule.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(rule));
  const auto initial = Schedule::next(trigger, now_);
  ASSERT_TRUE(initial);
  EXPECT_EQ(hub_->dashboard().at("rules").at(0).at("nextRunAt"), Schedule::format(*initial));

  trigger["solar"]["offsetMinutes"] = 0;
  AutomationRule edited{"solar", "Porch light", TriggerType::Schedule, trigger};
  edited.addAction(rule.actions().front());
  ASSERT_TRUE(hub_->updateRule(edited));
  const auto editedRun = *initial + 20 * 60;
  EXPECT_EQ(hub_->dashboard().at("rules").at(0).at("nextRunAt"), Schedule::format(editedRun));

  ASSERT_TRUE(hub_->setRuleEnabled("solar", false));
  EXPECT_TRUE(hub_->dashboard().at("rules").at(0).at("nextRunAt").is_null());
  now_ = editedRun;
  hub_->tickSchedules(now_);
  EXPECT_EQ(database_->event_count(), 0U);
  ASSERT_TRUE(hub_->setRuleEnabled("solar", true));
  const auto resumed = Schedule::next(trigger, now_);
  ASSERT_TRUE(resumed);
  EXPECT_EQ(hub_->dashboard().at("rules").at(0).at("nextRunAt"), Schedule::format(*resumed));
  now_ = *resumed;
  hub_->tickSchedules(now_);
  hub_->tickSchedules(now_ + 1);
  ASSERT_TRUE(hub_->start("home"));
  hub_->tickSchedules(now_ + 2);
  EXPECT_EQ(database_->event_count(), 1U);
  ASSERT_TRUE(database_->listRules("home"));
  EXPECT_EQ(database_->listRules("home")->front().lastFiredAt, now_);
  EXPECT_TRUE(hub_->devices().state("a")->at("powerOn").get<bool>());
}

TEST_F(TriggerEngineTest, RechecksAnEmptySolarWindowOnTheNextUtcDay) {
  auto trigger = porchSchedule();
  trigger["timezone"] = "UTC";
  trigger["solar"]["latitude"] = 90;
  trigger["solar"]["weekdays"] = {1};
  const auto polarSunset = Schedule::next(trigger, 1884805200);  // Two days before the 2029 sunset.
  ASSERT_TRUE(polarSunset);
  now_ = *polarSunset - 367 * 86400;
  ASSERT_TRUE(hub_->start("home"));
  ASSERT_TRUE(hub_->addRule({"solar", "Polar sunset", TriggerType::Schedule, trigger}));
  EXPECT_TRUE(hub_->dashboard().at("rules").at(0).at("nextRunAt").is_null());
  now_ += 86400;
  hub_->tickSchedules(now_);
  EXPECT_EQ(hub_->dashboard().at("rules").at(0).at("nextRunAt"), Schedule::format(*polarSunset));
}

TEST_F(TriggerEngineTest, RecordsScheduledRunAndLinksDownstreamRunWithOrderedOutcomes) {
  AutomationRule scheduled{"clock", "Every minute", TriggerType::Schedule, {{"cron", "* * * * *"}}};
  scheduled.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(scheduled));
  auto follow = stateRule("follow", "a", true, "b", "unsupported");
  follow.addAction({"b", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(follow));

  now_ += 60;
  hub_->tickSchedules(now_);
  const auto root = hub_->ruleJson(scheduled).at("recentRuns").at(0);
  const auto child = hub_->ruleJson(follow).at("recentRuns").at(0);
  EXPECT_EQ(root.at("status"), "SUCCEEDED");
  EXPECT_EQ(root.at("triggerType"), "SCHEDULE");
  EXPECT_EQ(root.at("startedAt"), now_);
  EXPECT_TRUE(root.at("parentRunId").is_null());
  EXPECT_EQ(child.at("parentRunId"), root.at("id"));
  EXPECT_EQ(child.at("triggerType"), "DEVICE_STATE");
  EXPECT_EQ(child.at("trigger").at("deviceId"), "a");
  EXPECT_EQ(child.at("status"), "FAILED");
  EXPECT_EQ(child.at("actions").at(0).at("succeeded"), false);
  EXPECT_EQ(child.at("actions").at(0).at("command"), "unsupported");
  EXPECT_FALSE(child.at("actions").at(0).at("error").get<std::string>().empty());
  EXPECT_EQ(child.at("actions").at(1).at("succeeded"), true);
  EXPECT_EQ(events_.back().at("type"), "snapshot");
  EXPECT_EQ(events_.back().at("payload").at("rules").at(1).at("recentRuns").at(0), child);
  ASSERT_TRUE(hub_->start("home"));
  EXPECT_EQ(hub_->ruleJson(follow).at("recentRuns").at(0), child);
  EXPECT_TRUE(database_->listRuleRuns("other", follow.id()).empty());
}

TEST_F(TriggerEngineTest, InterruptedDispatchIsVisibleAfterRestartWithoutReplay) {
  AutomationRule scheduled{"clock", "Every minute", TriggerType::Schedule, {{"cron", "* * * * *"}}};
  scheduled.addAction({"a", "turnOn", nlohmann::json::object()});
  scheduled.addAction({"b", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(scheduled));
  hub_->setEventSink([](const nlohmann::json& event) {
    if (event.at("type") == "device_state") {
      throw std::runtime_error("interrupt dispatch after the first device change");
    }
  });
  now_ += 60;
  EXPECT_THROW(hub_->tickSchedules(now_), std::runtime_error);
  const auto started = hub_->ruleJson(scheduled).at("recentRuns").at(0);
  EXPECT_EQ(started.at("status"), "RUNNING");
  hub_->setEventSink({});

  ASSERT_TRUE(hub_->start("home"));
  hub_->tickSchedules(now_ + 1);
  const auto history = hub_->ruleJson(scheduled).at("recentRuns");
  ASSERT_EQ(history.size(), 1U);
  EXPECT_EQ(history.at(0).at("id"), started.at("id"));
  EXPECT_EQ(history.at(0).at("status"), "INCOMPLETE");
  EXPECT_TRUE(history.at(0).at("actions").empty());
  EXPECT_TRUE(hub_->devices().state("a")->at("powerOn").get<bool>());
  EXPECT_FALSE(hub_->devices().state("b")->at("powerOn").get<bool>());
  EXPECT_EQ(database_->event_count(), 1U);
}

TEST_F(TriggerEngineTest, ShowsTenMostRecentManualRunsInDispatchOrder) {
  AutomationRule manual{"manual", "Manual", TriggerType::Manual, nlohmann::json::object()};
  manual.addAction({"a", "turnOn", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(manual));
  const TriggerEvent event{"manual", "", {{"ruleId", manual.id()}}};
  for (int run = 0; run < 12; ++run) {
    RuleRunReport report;
    hub_->handleEvent(event, &report);
    EXPECT_EQ(hub_->ruleJson(manual).at("recentRuns").at(0).at("actions"), report.actions);
  }
  const auto history = hub_->ruleJson(manual).at("recentRuns");
  ASSERT_EQ(history.size(), 10U);
  EXPECT_EQ(history.front().at("id"), "12");
  EXPECT_EQ(history.back().at("id"), "3");
}

TEST_F(TriggerEngineTest, CapsActionsAndRulesInAChain) {
  AutomationRule manual{"many-actions", "Bounded", TriggerType::Manual, nlohmann::json::object()};
  for (int count = 0; count < 300; ++count) {
    manual.addAction({"b", "turnOn", nlohmann::json::object()});
  }
  ASSERT_TRUE(hub_->addRule(manual));
  hub_->handleEvent({"manual", "", {{"ruleId", "many-actions"}}});
  EXPECT_EQ(database_->event_count(), 256U);
  const auto run = hub_->ruleJson(manual).at("recentRuns").at(0);
  EXPECT_EQ(run.at("status"), "TRUNCATED");
  EXPECT_EQ(run.at("actions").size(), 256U);
  for (int count = 0; count < 65; ++count) {
    ASSERT_TRUE(
        hub_->addRule(stateRule("limit-" + std::to_string(count), "a", true, "b", "turnOff")));
  }
  hub_->sendCommand("a", "turnOn", {}, "user");
  EXPECT_EQ(database_->event_count(), 256U + 1U + 64U);
}

TEST_F(TriggerEngineTest, ScheduleClaimsFailClosedAndCannotBeClaimedTwice) {
  auto database = std::make_unique<InMemoryDatabase>();
  database->connect();
  const auto record = RuleRecord::fromRule(
      AutomationRule{"r", "Schedule", TriggerType::Schedule, {{"cron", "* * * * *"}}}, "home");
  ASSERT_TRUE(database->saveRule(record));
  EXPECT_TRUE(database->claimScheduledRun("home", "r", now_));
  EXPECT_FALSE(database->claimScheduledRun("home", "r", now_));
  EXPECT_FALSE(database->claimScheduledRun("other", "r", now_ + 60));
  EXPECT_TRUE(database->saveRule(record));  // saving configuration preserves the claim
  EXPECT_FALSE(database->claimScheduledRun("home", "r", now_));
}

TEST_F(TriggerEngineTest, RejectsInvalidTriggersAndTypedComparisons) {
  AutomationRule schedule{"bad", "Invalid", TriggerType::Schedule, {{"cron", "nope"}}};
  EXPECT_EQ(hub_->addRule(schedule).status, RuleWriteStatus::InvalidTrigger);
  AutomationRule state{"bad",
                       "Invalid",
                       TriggerType::DeviceState,
                       {{"deviceId", "a"}, {"attribute", "powerOn"}, {"equals", "true"}}};
  EXPECT_EQ(hub_->addRule(state).status, RuleWriteStatus::InvalidTrigger);
}

}  // namespace
}  // namespace homestr
