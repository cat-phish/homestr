#include "homestr/services/device_manager.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "homestr/models/light.hpp"
#include "homestr/models/smart_speaker.hpp"
#include "homestr/services/database.hpp"
#include "homestr/services/device_driver.hpp"

namespace homestr {
namespace {

DeviceRecord makeLightRecord(std::string id = "light-1") {
  DeviceRecord record;
  record.id = std::move(id);
  record.householdId = "house-1";
  record.name = "Kitchen Ceiling";
  record.ipAddress = "192.168.1.40";
  record.deviceType = "light";
  record.status = "ONLINE";
  record.attributes = {{"brightness", 80}, {"color", "#FFAA00"}};
  return record;
}

DeviceRecord makeSpeakerRecord() {
  DeviceRecord record;
  record.id = "speaker-1";
  record.householdId = "house-1";
  record.name = "Living Room Speaker";
  record.ipAddress = "192.168.1.41";
  record.deviceType = "speaker";
  record.status = "ONLINE";
  record.attributes = {{"connected", true}, {"volume", 25}};
  return record;
}

class DeviceManagerTest : public ::testing::Test {
 protected:
  void SetUp() override { database_.connect(); }

  InMemoryDatabase database_;
  DeviceManager manager_{database_};
};

TEST_F(DeviceManagerTest, RegisterAddsDeviceAndPersistsIt) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  EXPECT_EQ(manager_.size(), 1U);
  EXPECT_TRUE(database_.findDevice("light-1").has_value());
}

TEST_F(DeviceManagerTest, RegisterRejectsDuplicateId) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  EXPECT_FALSE(manager_.registerDevice(makeLightRecord()));
  EXPECT_EQ(manager_.size(), 1U);
}

TEST_F(DeviceManagerTest, MaterialisesLightSubclassWithItsAttributes) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  auto* light = dynamic_cast<Light*>(manager_.findById("light-1"));
  ASSERT_NE(light, nullptr);
  EXPECT_EQ(light->brightness(), 80);
  EXPECT_EQ(light->color(), "#FFAA00");
}

TEST_F(DeviceManagerTest, MaterialisesSpeakerSubclassWithItsAttributes) {
  ASSERT_TRUE(manager_.registerDevice(makeSpeakerRecord()));

  auto* speaker = dynamic_cast<SmartSpeaker*>(manager_.findById("speaker-1"));
  ASSERT_NE(speaker, nullptr);
  EXPECT_TRUE(speaker->connected());
  EXPECT_EQ(speaker->volume(), 25);
}

TEST_F(DeviceManagerTest, SendCommandAppliesStateAndAudits) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  const CommandResult result =
      manager_.sendCommand("light-1", "setBrightness", {{"level", 42}}, "user-1");

  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(dynamic_cast<Light*>(manager_.findById("light-1"))->brightness(), 42);
  EXPECT_EQ(database_.findDevice("light-1")->attributes.at("brightness"), 42);
  EXPECT_EQ(database_.event_count(), 1U);
}

TEST_F(DeviceManagerTest, SendCommandClampsOutOfRangeBrightness) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  ASSERT_TRUE(manager_.sendCommand("light-1", "setBrightness", {{"level", 500}}, "user-1").ok);

  EXPECT_EQ(dynamic_cast<Light*>(manager_.findById("light-1"))->brightness(), 100);
}

TEST_F(DeviceManagerTest, SendCommandRejectsUnknownDevice) {
  const CommandResult result = manager_.sendCommand("nope", "turnOn", {}, "user-1");

  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("unknown device"), std::string::npos);
}

TEST_F(DeviceManagerTest, SendCommandRejectsCommandForWrongDeviceType) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  const CommandResult result = manager_.sendCommand("light-1", "play", {}, "user-1");

  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("unsupported command"), std::string::npos);
}

TEST_F(DeviceManagerTest, FailedCommandIsStillAudited) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  ASSERT_FALSE(manager_.sendCommand("light-1", "setColor", {{"color", "red"}}, "user-1").ok);

  EXPECT_EQ(database_.event_count(), 1U);
}

TEST_F(DeviceManagerTest, UnregisterRemovesFromMemoryAndDatabase) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  ASSERT_TRUE(manager_.unregisterDevice("light-1"));

  EXPECT_EQ(manager_.size(), 0U);
  EXPECT_FALSE(database_.findDevice("light-1").has_value());
  EXPECT_EQ(manager_.findById("light-1"), nullptr);
}

TEST_F(DeviceManagerTest, LoadHouseholdRehydratesOnlyThatHousehold) {
  DeviceRecord other = makeLightRecord("light-2");
  other.householdId = "house-2";
  ASSERT_TRUE(database_.saveDevice(makeLightRecord()));
  ASSERT_TRUE(database_.saveDevice(other));

  EXPECT_EQ(manager_.loadHousehold("house-1"), 1U);
  EXPECT_NE(manager_.findById("light-1"), nullptr);
  EXPECT_EQ(manager_.findById("light-2"), nullptr);
}

TEST_F(DeviceManagerTest, SnapshotReportsEveryLoadedDevice) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));
  ASSERT_TRUE(manager_.registerDevice(makeSpeakerRecord()));

  const nlohmann::json snapshot = manager_.snapshot();

  ASSERT_TRUE(snapshot.is_array());
  EXPECT_EQ(snapshot.size(), 2U);
}

TEST(OfflineDeviceTest, CommandsFailWhileDeviceIsOffline) {
  InMemoryDatabase database;
  database.connect();
  DeviceManager manager{database};
  DeviceRecord record = makeLightRecord();
  record.status = "OFFLINE";
  ASSERT_TRUE(manager.registerDevice(record));

  const CommandResult result = manager.sendCommand("light-1", "turnOn", {}, "user-1");

  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.error, "device unreachable");
}

// Records what DeviceManager asked it to send and answers with a preset status.
class FakeDriver : public DeviceDriver {
 public:
  explicit FakeDriver(DriverResult answer, std::vector<std::string>* sent)
      : answer_(std::move(answer)), sent_(sent) {}

  DriverResult send(const SmartDevice& /*device*/, std::string_view command,
                    const nlohmann::json& /*params*/) override {
    sent_->emplace_back(command);
    return answer_;
  }

 private:
  DriverResult answer_;
  std::vector<std::string>* sent_;
};

class DriverBackedDeviceTest : public ::testing::Test {
 protected:
  void SetUp() override { database_.connect(); }

  DeviceManager managerAnswering(DriverResult answer) {
    return DeviceManager{
        database_, [this, answer](const DeviceRecord& record) -> std::unique_ptr<DeviceDriver> {
          if (record.metadata.value("driver", std::string{}) != "fake") {
            return nullptr;
          }
          return std::make_unique<FakeDriver>(answer, &sent_);
        }};
  }

  static DeviceRecord drivenLight(std::string status = "ONLINE") {
    DeviceRecord record = makeLightRecord();
    record.status = std::move(status);
    record.metadata = {{"driver", "fake"}, {"lightId", "3"}};
    return record;
  }

  InMemoryDatabase database_;
  std::vector<std::string> sent_;
};

TEST_F(DriverBackedDeviceTest, SentCommandMutatesModelAndPersists) {
  DeviceManager manager = managerAnswering(DriverResult::sent());
  ASSERT_TRUE(manager.registerDevice(drivenLight()));

  const CommandResult result = manager.sendCommand("light-1", "turnOn", {}, "user-1");

  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(sent_, std::vector<std::string>{"turnOn"});
  EXPECT_TRUE(manager.state("light-1")->at("powerOn").get<bool>());
  EXPECT_TRUE(database_.findDevice("light-1")->powerOn);
}

TEST_F(DriverBackedDeviceTest, MetadataSurvivesStateWrites) {
  DeviceManager manager = managerAnswering(DriverResult::sent());
  ASSERT_TRUE(manager.registerDevice(drivenLight()));

  ASSERT_TRUE(manager.sendCommand("light-1", "setBrightness", {{"level", 20}}, "user-1").ok);

  const auto stored = database_.findDevice("light-1");
  ASSERT_TRUE(stored.has_value());
  EXPECT_EQ(stored->metadata.value("driver", std::string{}), "fake");
  EXPECT_EQ(stored->metadata.value("lightId", std::string{}), "3");
}

TEST_F(DriverBackedDeviceTest, UnreachableLeavesStateMarksErrorAndAudits) {
  DeviceManager manager = managerAnswering(DriverResult::unreachable("bridge down"));
  ASSERT_TRUE(manager.registerDevice(drivenLight()));

  const CommandResult result = manager.sendCommand("light-1", "turnOn", {}, "user-1");

  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.error, "bridge down");
  const auto state = manager.state("light-1");
  EXPECT_FALSE(state->at("powerOn").get<bool>());
  EXPECT_EQ(state->at("status"), "ERROR");
  EXPECT_EQ(database_.findDevice("light-1")->status, "ERROR");
  EXPECT_EQ(database_.event_count(), 1U);
}

TEST_F(DriverBackedDeviceTest, SuccessfulSendRecoversAnErroredDevice) {
  DeviceManager manager = managerAnswering(DriverResult::sent());
  ASSERT_TRUE(manager.registerDevice(drivenLight("ERROR")));

  ASSERT_TRUE(manager.sendCommand("light-1", "turnOn", {}, "user-1").ok);

  EXPECT_EQ(manager.state("light-1")->at("status"), "ONLINE");
}

TEST_F(DriverBackedDeviceTest, RejectedCommandKeepsStatus) {
  DeviceManager manager = managerAnswering(DriverResult::rejected("unsupported"));
  ASSERT_TRUE(manager.registerDevice(drivenLight()));

  EXPECT_FALSE(manager.sendCommand("light-1", "play", {}, "user-1").ok);
  EXPECT_EQ(manager.state("light-1")->at("status"), "ONLINE");
  EXPECT_EQ(database_.event_count(), 1U);
}

TEST_F(DriverBackedDeviceTest, DevicesWithoutDriverStaySimulated) {
  DeviceManager manager = managerAnswering(DriverResult::unreachable("never called"));
  ASSERT_TRUE(manager.registerDevice(makeLightRecord()));

  EXPECT_TRUE(manager.sendCommand("light-1", "turnOn", {}, "user-1").ok);
  EXPECT_TRUE(sent_.empty());
}

class EchoDeviceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    database_.connect();
    answer_ = DriverResult::sent();
    answer_.hardwareAddress = "001122aabbcc";
    answer_.speakerReport =
        SpeakerReport{PlaybackState::Stopped, 25, false, false, false, true, true};
  }

  class Echo final : public DeviceDriver {
   public:
    explicit Echo(EchoDeviceTest& fixture) : fixture_(fixture) {}

    DriverResult send(const SmartDevice&, std::string_view command,
                      const nlohmann::json& params) override {
      fixture_.command_ = command;
      fixture_.params_ = params;
      return fixture_.answer_;
    }

   private:
    EchoDeviceTest& fixture_;
  };

  DriverFactory factory() {
    return [this](const DeviceRecord&) { return std::make_unique<Echo>(*this); };
  }

  InMemoryDatabase database_;
  DriverResult answer_;
  std::string command_;
  nlohmann::json params_;
};

TEST_F(EchoDeviceTest, ManualRegistrationPersistsIdentityAndRefreshesAfterReload) {
  DeviceManager manager{database_, factory()};
  auto record = makeSpeakerRecord();
  record.id.clear();
  ASSERT_TRUE(manager.registerEcho(record).ok);
  EXPECT_EQ(command_, "connect");
  EXPECT_TRUE(manager.state(record.id)->at("connected"));
  EXPECT_EQ(database_.findDevice(record.id)->metadata.at("hardwareAddress"), "001122aabbcc");

  auto duplicate = record;
  duplicate.ipAddress = "echo.local";
  EXPECT_FALSE(manager.registerEcho(duplicate).ok);
  EXPECT_EQ(duplicate.id, record.id);

  DeviceManager restarted{database_, factory()};
  ASSERT_EQ(restarted.loadHousehold(record.householdId), 1U);
  EXPECT_EQ(restarted.state(record.id)->at("status"), "OFFLINE");
  nlohmann::json broadcast;
  restarted.setStateObserver([&](const auto&, const auto& after) { broadcast = after; });
  answer_.speakerReport->volume = 65;
  restarted.refreshSpeakers();
  EXPECT_EQ(broadcast.at("volume"), 65);
  EXPECT_EQ(broadcast.at("status"), "ONLINE");
  EXPECT_EQ(database_.event_count(), 0U);
}

TEST_F(EchoDeviceTest, RegistrationCanBeRetriedAfterConnectionFailure) {
  DeviceManager manager{database_, factory()};
  auto record = makeSpeakerRecord();
  const auto online = answer_;
  answer_ = DriverResult::unreachable("Echo disconnected");
  EXPECT_EQ(manager.registerEcho(record).error, "Echo disconnected");
  EXPECT_EQ(manager.size(), 0U);
  EXPECT_TRUE(database_.listDevices(record.householdId).empty());

  answer_ = online;
  ASSERT_TRUE(manager.registerEcho(record).ok);
  EXPECT_EQ(manager.size(), 1U);
}

TEST_F(EchoDeviceTest, CommandsUseDriverReportsAndAnUnreachableSpeakerCanRecover) {
  DeviceManager manager{database_, factory()};
  auto record = makeSpeakerRecord();
  ASSERT_TRUE(manager.registerEcho(record).ok);
  answer_.speakerReport->playback = PlaybackState::Playing;
  ASSERT_TRUE(manager.sendCommand(record.id, "play", nlohmann::json::object(), "user").ok);
  EXPECT_EQ(command_, "play");
  EXPECT_EQ(manager.state(record.id)->at("playbackState"), "PLAYING");

  answer_.speakerReport->volume = 50;
  ASSERT_TRUE(manager.sendCommand(record.id, "setVolume", {{"level", 50}}, "user").ok);
  EXPECT_EQ(command_, "setVolume");
  EXPECT_EQ(params_.at("level"), 50);
  EXPECT_EQ(manager.state(record.id)->at("volume"), 50);

  const auto online = answer_;
  answer_.status = DriverStatus::Rejected;
  answer_.error = "mute unconfirmed";
  EXPECT_FALSE(manager.sendCommand(record.id, "mute", nlohmann::json::object(), "user").ok);
  EXPECT_EQ(manager.state(record.id)->at("muted"), false);

  nlohmann::json broadcast;
  manager.setStateObserver([&](const auto&, const auto& after) { broadcast = after; });
  answer_ = DriverResult::unreachable("Echo disconnected");
  EXPECT_FALSE(manager.sendCommand(record.id, "stop", nlohmann::json::object(), "user").ok);
  EXPECT_EQ(broadcast.at("status"), "ERROR");
  EXPECT_EQ(broadcast.at("connected"), false);
  answer_ = online;
  manager.refreshSpeakers();
  EXPECT_EQ(broadcast.at("status"), "ONLINE");
  EXPECT_EQ(broadcast.at("playbackState"), "PLAYING");
  EXPECT_EQ(database_.event_count(), 4U);
}

DeviceRecord hueCandidate(std::string id, std::string lightId) {
  DeviceRecord record = makeLightRecord(std::move(id));
  record.householdId = "";
  record.metadata = {{"driver", "hue"}, {"lightId", std::move(lightId)}};
  return record;
}

DeviceManager managerDiscovering(Database& database, std::vector<DeviceRecord> found) {
  return DeviceManager{database, nullptr, [found] { return found; }};
}

TEST(DiscoveryTest, ReturnsWhatTheSourceFinds) {
  InMemoryDatabase database;
  database.connect();
  DeviceManager manager = managerDiscovering(database, {hueCandidate("a", "1")});

  const auto found = manager.discover();

  ASSERT_EQ(found.size(), 1U);
  EXPECT_EQ(found.at(0).metadata.at("lightId"), "1");
}

TEST(DiscoveryTest, DropsCandidatesRegisteredUnderTheSameId) {
  InMemoryDatabase database;
  database.connect();
  DeviceManager manager =
      managerDiscovering(database, {hueCandidate("a", "1"), hueCandidate("b", "2")});
  DeviceRecord registered = hueCandidate("a", "1");
  registered.householdId = "house-1";
  ASSERT_TRUE(manager.registerDevice(registered));

  const auto found = manager.discover();

  ASSERT_EQ(found.size(), 1U);
  EXPECT_EQ(found.at(0).id, "b");
}

TEST(DiscoveryTest, DropsLightsRegisteredByHandUnderAnotherId) {
  InMemoryDatabase database;
  database.connect();
  DeviceManager manager = managerDiscovering(database, {hueCandidate("discovered-id", "3")});
  DeviceRecord manual = hueCandidate("hand-made-uuid", "3");
  manual.householdId = "house-1";
  ASSERT_TRUE(manager.registerDevice(manual));

  EXPECT_TRUE(manager.discover().empty());
}

TEST(DiscoveryTest, NoSourceMeansNoCandidates) {
  InMemoryDatabase database;
  database.connect();
  DeviceManager manager{database, nullptr, nullptr};

  EXPECT_TRUE(manager.discover().empty());
}

TEST_F(DeviceManagerTest, RenamePersistsTrimmedNameAndAudits) {
  DeviceRecord record = makeLightRecord();
  record.metadata = {{"driver", "none"}, {"lightId", "7"}};
  ASSERT_TRUE(manager_.registerDevice(record));

  EXPECT_EQ(manager_.renameDevice("light-1", "  Sofa lamp \n", "admin-1"), RenameResult::Renamed);

  EXPECT_EQ(manager_.state("light-1")->at("name"), "Sofa lamp");
  const auto stored = database_.findDevice("light-1");
  ASSERT_TRUE(stored.has_value());
  EXPECT_EQ(stored->name, "Sofa lamp");
  EXPECT_EQ(stored->metadata.value("lightId", std::string{}), "7");
  EXPECT_EQ(stored->attributes.at("brightness"), 80);
  EXPECT_EQ(database_.event_count(), 1U);
}

TEST_F(DeviceManagerTest, RenameRejectsBlankOrOverlongNames) {
  ASSERT_TRUE(manager_.registerDevice(makeLightRecord()));

  EXPECT_EQ(manager_.renameDevice("light-1", "", "admin-1"), RenameResult::InvalidName);
  EXPECT_EQ(manager_.renameDevice("light-1", " \t ", "admin-1"), RenameResult::InvalidName);
  EXPECT_EQ(manager_.renameDevice("light-1", std::string(101, 'x'), "admin-1"),
            RenameResult::InvalidName);
  EXPECT_EQ(manager_.renameDevice("light-1", std::string(100, 'x'), "admin-1"),
            RenameResult::Renamed);
}

TEST_F(DeviceManagerTest, RenameReportsUnknownDevice) {
  EXPECT_EQ(manager_.renameDevice("ghost", "Name", "admin-1"), RenameResult::UnknownDevice);
}

TEST(RenameStorageTest, FailedWriteKeepsTheOldName) {
  class FailingSaves : public InMemoryDatabase {
   public:
    bool failSaves = false;

    bool saveDevice(const DeviceRecord& record) override {
      return !failSaves && InMemoryDatabase::saveDevice(record);
    }
  } database;

  database.connect();
  DeviceManager manager{database, nullptr, nullptr};
  ASSERT_TRUE(manager.registerDevice(makeLightRecord()));
  database.failSaves = true;

  EXPECT_EQ(manager.renameDevice("light-1", "New name", "admin-1"), RenameResult::StorageFailed);

  EXPECT_EQ(manager.state("light-1")->at("name"), "Kitchen Ceiling");
  EXPECT_EQ(database.event_count(), 1U);  // the failed attempt is still audited
}

}  // namespace
}  // namespace homestr
