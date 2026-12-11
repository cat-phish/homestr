#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "homestr/models/automation_rule.hpp"
#include "homestr/models/user.hpp"

namespace homestr {

// Connection parameters, normally read from the environment
// (DB_HOST/DB_PORT/...). See .env.example.
struct DatabaseConfig {
  std::string host = "db";
  int port = 3306;
  std::string schema = "homestr_db";
  std::string user = "homestr_user";
  std::string password;

  // Builds the Connector/C++ URL, e.g. "jdbc:mariadb://db:3306/homestr_db".
  std::string connectionUrl() const;

  // Reads DB_HOST, DB_PORT, MARIADB_DATABASE, MARIADB_USER, MARIADB_PASSWORD.
  static DatabaseConfig fromEnvironment();
};

// Flat projection of `devices` joined with its subtype table. The polymorphic
// SmartDevice objects are reconstructed by DeviceManager, which keeps the
// persistence layer free of the domain hierarchy.
struct DeviceRecord {
  std::string id;
  std::string householdId;
  std::string name;
  std::string ipAddress;
  std::string deviceType = "generic";  // light | speaker | generic
  std::string status = "OFFLINE";
  bool powerOn = false;
  nlohmann::json attributes = nlohmann::json::object();
  // `devices.metadata`: vendor/driver configuration, e.g.
  // {"driver":"hue","lightId":"3"}. A Hue bridge record also holds its private API key.
  nlohmann::json metadata = nlohmann::json::object();
  std::optional<std::string> roomId = std::nullopt;
};

struct RoomRecord {
  std::string id;
  std::string householdId;
  std::string name;
  std::optional<std::string> floor;
  std::vector<std::string> deviceIds;

  nlohmann::json toJson() const;
};

struct UserRecord {
  std::string id;
  std::string name;
  std::string email;
  std::string passwordHash;
  std::string role = "user";

  User toUser() const;
};

enum class UserWriteStatus { Saved, EmailTaken, NotFound, StorageError };

struct SessionRecord {
  std::string tokenHash;
  std::string userId;
  std::int64_t expiresAt = 0;
};

// Flat rule projection; action vector order maps to sequence_no.
struct RuleRecord {
  std::string id;
  std::string householdId;
  std::string name;
  bool enabled = true;
  std::string triggerType = "MANUAL";
  nlohmann::json triggerPayload = nlohmann::json::object();
  std::vector<RuleAction> actions;
  std::optional<std::int64_t> lastFiredAt;
  nlohmann::json condition = nullptr;

  AutomationRule toRule() const;
  static RuleRecord fromRule(const AutomationRule& rule, const std::string& householdId);
};

struct LightTimerRecord {
  std::string id;
  std::string householdId;
  std::string deviceId;
  std::string creatorId;
  std::int64_t deadline = 0;
  std::string status = "PENDING";

  nlohmann::json toJson() const;
};

// Persistence boundary. Controllers and services depend on this interface only,
// so unit tests can substitute the in-memory implementation.
class Database {
 public:
  virtual ~Database() = default;

  // Opens the connection (or validates the fake). Returns false on failure
  // instead of throwing, so main() can retry while MariaDB is still booting.
  virtual bool connect() = 0;

  virtual bool isConnected() const = 0;

  virtual std::optional<UserRecord> findUserByEmail(const std::string& email) = 0;

  // Inserts the account and joins it to the household as a `member`, atomically.
  // The email must be unique ignoring case.
  virtual UserWriteStatus createUser(const UserRecord& user, const std::string& householdId) = 0;

  // Overwrites name, email and password hash of the user with `user.id`.
  // `revokeSessions` deletes the user's sessions in the same transaction, which a
  // password change needs. The email must stay unique ignoring case.
  virtual UserWriteStatus updateUser(const UserRecord& user, bool revokeSessions) = 0;

  // Removes the account; its sessions and household membership go with it.
  virtual UserWriteStatus deleteUser(const std::string& userId) = 0;

  virtual bool updatePasswordHash(const std::string& email, const std::string& hash) = 0;
  virtual bool saveSession(const SessionRecord& session, const std::string& verifiedHash) = 0;
  virtual std::optional<UserRecord> findSessionUser(const std::string& tokenHash,
                                                    std::int64_t now) = 0;
  virtual bool deleteSession(const std::string& tokenHash) = 0;

  // nullopt means a read failure, distinct from a successful empty household.
  virtual std::optional<std::vector<RuleRecord>> listRules(const std::string& householdId) = 0;
  virtual bool saveRule(const RuleRecord& record) = 0;
  virtual bool claimScheduledRun(const std::string& householdId, const std::string& ruleId,
                                 std::int64_t minute) = 0;
  virtual bool deleteRule(const std::string& householdId, const std::string& ruleId) = 0;

  // History is best effort. A zero ID means the start could not be recorded.
  virtual std::int64_t startRuleRun(const std::string& householdId, const AutomationRule& rule,
                                    std::int64_t startedAt, std::int64_t parentRunId) = 0;
  virtual void finishRuleRun(const std::string& householdId, std::int64_t runId,
                             const std::string& status, const nlohmann::json& actions,
                             const std::string& skipReason) = 0;
  virtual void interruptRuleRuns(const std::string& householdId) = 0;
  virtual nlohmann::json listRuleRuns(const std::string& householdId,
                                      const std::string& ruleId) = 0;

  // Timer writes return nullopt for a storage error and false for a conflict.
  virtual std::optional<bool> createLightTimer(const LightTimerRecord& timer) = 0;
  virtual std::optional<bool> transitionLightTimer(const std::string& householdId,
                                                   const std::string& id, const std::string& from,
                                                   const std::string& to) = 0;
  // A cutoff selects only pending timers due at or before it.
  virtual std::optional<std::vector<LightTimerRecord>> listLightTimers(
      const std::string& householdId, std::optional<std::int64_t> dueAt = std::nullopt) = 0;
  virtual bool recoverLightTimers(const std::string& householdId, std::int64_t now) = 0;

  virtual nlohmann::json listRooms(const std::string& householdId) = 0;
  // Room writes return nullopt for a storage failure and false for a missing resource.
  virtual std::optional<bool> saveRoom(const RoomRecord& room, bool creating) = 0;
  virtual std::optional<bool> deleteRoom(const std::string& householdId, const std::string& id) = 0;
  virtual std::optional<bool> assignDeviceRoom(const std::string& householdId,
                                               const std::string& deviceId,
                                               const std::optional<std::string>& roomId) = 0;

  virtual std::vector<DeviceRecord> listDevices(const std::string& householdId) = 0;

  virtual std::optional<DeviceRecord> findDevice(const std::string& deviceId) = 0;

  // Insert or update, keyed on DeviceRecord::id. Used by both registration and
  // state writes after a command.
  virtual bool saveDevice(const DeviceRecord& record) = 0;

  // Writes a bridge and its light registrations as one transaction.
  virtual bool saveDevices(const std::vector<DeviceRecord>& records) = 0;

  virtual bool deleteDevice(const std::string& deviceId) = 0;

  virtual std::optional<nlohmann::json> listDeviceActivity(const std::string& householdId,
                                                           const std::string& deviceId) = 0;

  // Appends to `device_events`. Failures here must not fail the command itself.
  virtual bool recordEvent(const std::string& deviceId, const std::string& actorType,
                           const std::string& actorId, const std::string& command,
                           const nlohmann::json& payload, bool succeeded) = 0;
};

// Volatile Database used by the GoogleTest suites and by `docker compose` runs
// started with HOMESTR_WITH_MARIADB=OFF.
class InMemoryDatabase : public Database {
 public:
  bool connect() override;
  bool isConnected() const override;
  std::optional<UserRecord> findUserByEmail(const std::string& email) override;
  UserWriteStatus createUser(const UserRecord& user, const std::string& householdId) override;
  UserWriteStatus updateUser(const UserRecord& user, bool revokeSessions) override;
  UserWriteStatus deleteUser(const std::string& userId) override;
  bool updatePasswordHash(const std::string& email, const std::string& hash) override;
  bool saveSession(const SessionRecord& session, const std::string& verifiedHash) override;
  std::optional<UserRecord> findSessionUser(const std::string& tokenHash,
                                            std::int64_t now) override;
  bool deleteSession(const std::string& tokenHash) override;
  std::optional<std::vector<RuleRecord>> listRules(const std::string& householdId) override;
  bool saveRule(const RuleRecord& record) override;
  bool claimScheduledRun(const std::string& householdId, const std::string& ruleId,
                         std::int64_t minute) override;
  bool deleteRule(const std::string& householdId, const std::string& ruleId) override;
  std::int64_t startRuleRun(const std::string& householdId, const AutomationRule& rule,
                            std::int64_t startedAt, std::int64_t parentRunId) override;
  void finishRuleRun(const std::string& householdId, std::int64_t runId, const std::string& status,
                     const nlohmann::json& actions, const std::string& skipReason) override;
  void interruptRuleRuns(const std::string& householdId) override;
  nlohmann::json listRuleRuns(const std::string& householdId, const std::string& ruleId) override;
  std::optional<bool> createLightTimer(const LightTimerRecord& timer) override;
  std::optional<bool> transitionLightTimer(const std::string& householdId, const std::string& id,
                                           const std::string& from, const std::string& to) override;
  std::optional<std::vector<LightTimerRecord>> listLightTimers(
      const std::string& householdId, std::optional<std::int64_t> dueAt) override;
  bool recoverLightTimers(const std::string& householdId, std::int64_t now) override;
  nlohmann::json listRooms(const std::string& householdId) override;
  std::optional<bool> saveRoom(const RoomRecord& room, bool creating) override;
  std::optional<bool> deleteRoom(const std::string& householdId, const std::string& id) override;
  std::optional<bool> assignDeviceRoom(const std::string& householdId, const std::string& deviceId,
                                       const std::optional<std::string>& roomId) override;
  std::vector<DeviceRecord> listDevices(const std::string& householdId) override;
  std::optional<DeviceRecord> findDevice(const std::string& deviceId) override;
  bool saveDevice(const DeviceRecord& record) override;
  bool saveDevices(const std::vector<DeviceRecord>& records) override;
  bool deleteDevice(const std::string& deviceId) override;
  std::optional<nlohmann::json> listDeviceActivity(const std::string& householdId,
                                                   const std::string& deviceId) override;
  bool recordEvent(const std::string& deviceId, const std::string& actorType,
                   const std::string& actorId, const std::string& command,
                   const nlohmann::json& payload, bool succeeded) override;

  void addUser(UserRecord record);

  std::size_t event_count() const noexcept {
    const std::lock_guard<std::recursive_mutex> lock(mutex_);
    return events_.size();
  }

 private:
  struct StoredRuleRun {
    std::string householdId;
    nlohmann::json run;
  };

  mutable std::recursive_mutex mutex_;
  std::vector<SessionRecord> sessions_;
  std::vector<RuleRecord> rules_;
  std::vector<StoredRuleRun> ruleRuns_;
  std::vector<LightTimerRecord> lightTimers_;
  std::int64_t nextRunId_ = 1;
  bool connected_ = false;
  std::vector<UserRecord> users_;
  std::vector<DeviceRecord> devices_;
  std::vector<RoomRecord> rooms_;
  std::vector<nlohmann::json> events_;
};

// Returns a MariaDB-backed Database when the Connector/C++ is linked in
// (HOMESTR_HAS_MARIADB=1), otherwise an InMemoryDatabase.
std::unique_ptr<Database> makeDatabase(const DatabaseConfig& config);

}  // namespace homestr
