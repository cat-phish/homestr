#include "homestr/services/home_str.hpp"

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "homestr/models/automation_rule.hpp"
#include "homestr/services/database.hpp"

namespace homestr {
namespace {

constexpr const char* HOUSEHOLD = "house-1";

AutomationRule makeRule(std::string id = "rule-1") {
  AutomationRule rule{std::move(id), "Lights out", TriggerType::Schedule, {{"cron", "0 22 * * *"}}};
  rule.addAction(RuleAction{"light-1", "turnOff", {}});
  return rule;
}

DeviceRecord makeLightRecord() {
  DeviceRecord record;
  record.id = "light-1";
  record.householdId = HOUSEHOLD;
  record.name = "Kitchen Ceiling";
  record.ipAddress = "192.168.1.40";
  record.deviceType = "light";
  record.status = "ONLINE";
  record.attributes = {{"brightness", 80}, {"color", "#FFAA00"}};
  return record;
}

class HomeStrTest : public ::testing::Test {
 protected:
  void SetUp() override {
    auto database = std::make_unique<InMemoryDatabase>();
    database_ = database.get();
    hub_ = std::make_unique<HomeStr>(std::move(database));
    ASSERT_TRUE(hub_->start(HOUSEHOLD));
  }

  InMemoryDatabase* database_ = nullptr;  // owned by hub_
  std::unique_ptr<HomeStr> hub_;
};

TEST_F(HomeStrTest, addRuleAcceptsANewRule) {
  EXPECT_TRUE(hub_->addRule(makeRule()));
  EXPECT_EQ(hub_->rules().size(), 1U);
}

// Regression: the rule list used to accept the same id repeatedly, so re-running
// the seed script stacked up duplicates and every one of them fired.
TEST_F(HomeStrTest, addRuleRejectsADuplicateId) {
  ASSERT_TRUE(hub_->addRule(makeRule()));

  EXPECT_FALSE(hub_->addRule(makeRule()));
  EXPECT_EQ(hub_->rules().size(), 1U);
}

TEST_F(HomeStrTest, addRuleAcceptsADifferentId) {
  ASSERT_TRUE(hub_->addRule(makeRule("rule-1")));

  EXPECT_TRUE(hub_->addRule(makeRule("rule-2")));
  EXPECT_EQ(hub_->rules().size(), 2U);
}

TEST_F(HomeStrTest, setRuleEnabledTogglesTheNamedRule) {
  ASSERT_TRUE(hub_->addRule(makeRule()));

  ASSERT_TRUE(hub_->setRuleEnabled("rule-1", false));
  EXPECT_FALSE(hub_->rules().front().enabled());

  ASSERT_TRUE(hub_->setRuleEnabled("rule-1", true));
  EXPECT_TRUE(hub_->rules().front().enabled());
}

TEST_F(HomeStrTest, setRuleEnabledReportsAnUnknownRule) {
  EXPECT_FALSE(hub_->setRuleEnabled("nope", false));
}

TEST_F(HomeStrTest, handleEventFiresAMatchingRuleAndDispatchesItsActions) {
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  ASSERT_TRUE(hub_->devices().findById("light-1")->turnOn());
  ASSERT_TRUE(hub_->addRule(makeRule()));

  TriggerEvent event;
  event.kind = "schedule";
  event.data = {{"ruleId", "rule-1"}};
  const std::vector<std::string> fired = hub_->handleEvent(event);

  ASSERT_EQ(fired.size(), 1U);
  EXPECT_EQ(fired.front(), "rule-1");
  EXPECT_FALSE(hub_->devices().findById("light-1")->isOn());
}

TEST_F(HomeStrTest, handleEventSkipsADisabledRule) {
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  ASSERT_TRUE(hub_->addRule(makeRule()));
  ASSERT_TRUE(hub_->setRuleEnabled("rule-1", false));

  TriggerEvent event;
  event.kind = "schedule";
  event.data = {{"ruleId", "rule-1"}};

  EXPECT_TRUE(hub_->handleEvent(event).empty());
}

TEST_F(HomeStrTest, EditPersistsTheDefinitionAndKeepsTheDisabledState) {
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  ASSERT_TRUE(hub_->addRule(makeRule()));
  ASSERT_TRUE(hub_->setRuleEnabled("rule-1", false));
  AutomationRule edited{"rule-1", "Evening", TriggerType::Manual, nlohmann::json::object()};
  edited.addAction({"light-1", "turnOn", nlohmann::json::object()});

  ASSERT_TRUE(hub_->updateRule(edited));
  ASSERT_TRUE(hub_->start(HOUSEHOLD));
  auto rules = hub_->rules();
  ASSERT_EQ(rules.size(), 1U);
  EXPECT_EQ(rules[0].name(), "Evening");
  EXPECT_EQ(rules[0].triggerType(), TriggerType::Manual);
  EXPECT_FALSE(rules[0].enabled());
  ASSERT_EQ(rules[0].actions().size(), 1U);
  EXPECT_EQ(rules[0].actions()[0].command, "turnOn");
}

TEST_F(HomeStrTest, ManualRunReportsMixedResultsAndDeviceActivity) {
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  AutomationRule rule{"routine", "Bedtime", TriggerType::Manual, nlohmann::json::object()};
  rule.addAction({"light-1", "turnOff", nlohmann::json::object()});
  rule.addAction({"light-1", "invalid", nlohmann::json::object()});
  ASSERT_TRUE(hub_->addRule(rule));

  RuleRunReport report;
  EXPECT_EQ(hub_->handleEvent({"manual", "", {{"ruleId", "routine"}}}, &report),
            (std::vector<std::string>{"routine"}));
  ASSERT_EQ(report.actions.size(), 2U);
  EXPECT_EQ(report.actions[0].at("succeeded"), true);
  EXPECT_EQ(report.actions[1].at("succeeded"), false);
  EXPECT_FALSE(report.truncated);

  const auto activity = hub_->deviceActivity("light-1");
  ASSERT_TRUE(activity.has_value());
  ASSERT_EQ(activity->size(), 2U);
  EXPECT_EQ(activity->at(0).at("actorName"), "Bedtime");
  EXPECT_EQ(activity->at(0).at("succeeded"), false);
  EXPECT_EQ(activity->at(1).at("command"), "turnOff");
  EXPECT_FALSE(activity->at(1).contains("payload"));
  EXPECT_TRUE(database_->listDeviceActivity("another-house", "light-1")->empty());
}

TEST_F(HomeStrTest, DeviceActivityKeepsTheNewest100EntriesNewestFirst) {
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  for (int i = 0; i < 120; ++i) {
    ASSERT_TRUE(hub_->sendCommand("light-1", "setBrightness", {{"level", i % 100}}, "user-1").ok);
  }

  const auto activity = hub_->deviceActivity("light-1");
  ASSERT_TRUE(activity.has_value());
  ASSERT_EQ(activity->size(), 100U);
  // Ids are the event's position in the log, so newest-first means strictly descending.
  for (std::size_t i = 1; i < activity->size(); ++i) {
    EXPECT_GT(std::stoul(activity->at(i - 1).at("id").get<std::string>()),
              std::stoul(activity->at(i).at("id").get<std::string>()));
  }
}

TEST_F(HomeStrTest, dashboardReportsHouseholdDevicesAndRules) {
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  ASSERT_TRUE(hub_->addRule(makeRule()));

  const nlohmann::json payload = hub_->dashboard();

  EXPECT_EQ(payload.at("householdId"), HOUSEHOLD);
  ASSERT_TRUE(payload.at("devices").is_array());
  EXPECT_EQ(payload.at("devices").size(), 1U);
  ASSERT_TRUE(payload.at("rules").is_array());
  EXPECT_EQ(payload.at("rules").at(0).at("id"), "rule-1");
}

TEST_F(HomeStrTest, RenamePushesTheNewDeviceState) {
  std::vector<nlohmann::json> events;
  hub_->setEventSink([&events](const nlohmann::json& event) { events.push_back(event); });
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));

  ASSERT_EQ(hub_->renameDevice("light-1", "Sofa lamp", "admin-1"), RenameResult::Renamed);

  ASSERT_EQ(events.size(), 1U);
  EXPECT_EQ(events.at(0).at("type"), "device_state");
  EXPECT_EQ(events.at(0).at("device").at("name"), "Sofa lamp");
}

TEST_F(HomeStrTest, RemoveDropsTheDevicesRuleActionsAndPushesASnapshot) {
  DeviceRecord other = makeLightRecord();
  other.id = "light-2";
  ASSERT_TRUE(hub_->devices().registerDevice(makeLightRecord()));
  ASSERT_TRUE(hub_->devices().registerDevice(other));
  AutomationRule rule = makeRule();  // turnOff light-1
  rule.addAction(RuleAction{"light-2", "turnOff", {}});
  ASSERT_TRUE(hub_->addRule(rule));
  std::vector<nlohmann::json> events;
  hub_->setEventSink([&events](const nlohmann::json& event) { events.push_back(event); });

  ASSERT_TRUE(hub_->removeDevice("light-1"));

  EXPECT_EQ(hub_->devices().size(), 1U);
  ASSERT_EQ(hub_->rules().size(), 1U);
  ASSERT_EQ(hub_->rules().front().actions().size(), 1U);
  EXPECT_EQ(hub_->rules().front().actions().front().deviceId, "light-2");
  // The store cascades too, so a restart sees the same rule.
  const auto stored = database_->listRules(HOUSEHOLD);
  ASSERT_TRUE(stored.has_value());
  ASSERT_EQ(stored->size(), 1U);
  EXPECT_EQ(stored->front().actions.size(), 1U);
  ASSERT_EQ(events.size(), 1U);
  EXPECT_EQ(events.at(0).at("type"), "snapshot");
  EXPECT_EQ(events.at(0).at("payload").at("devices").size(), 1U);
}

TEST_F(HomeStrTest, RemoveReportsAnUnknownDevice) {
  EXPECT_FALSE(hub_->removeDevice("ghost"));
}

}  // namespace
}  // namespace homestr
