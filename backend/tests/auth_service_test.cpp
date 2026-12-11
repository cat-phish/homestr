#include "homestr/services/auth_service.hpp"

#include <memory>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

namespace homestr {
namespace {

class AuthServiceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    database_.connect();
    database_.addUser({"user-1", "Ada", "ada@example.com",
                       AuthService::hashPassword("correct-password"), "admin"});
    auth_ = std::make_unique<AuthService>(database_, [this] { return now_; });
  }

  InMemoryDatabase database_;
  std::int64_t now_ = 1'800'000'000;
  std::unique_ptr<AuthService> auth_;
};

TEST_F(AuthServiceTest, HashesAreSaltedAndVerifyOnlyTheCorrectPassword) {
  const auto first = AuthService::hashPassword("correct-password");
  const auto second = AuthService::hashPassword("correct-password");
  EXPECT_NE(first, second);
  EXPECT_TRUE(first.starts_with("$argon2id$"));
  EXPECT_TRUE(AuthService::verifyPassword("correct-password", first));
  EXPECT_FALSE(AuthService::verifyPassword("wrong", first));
  EXPECT_FALSE(AuthService::verifyPassword("anything", ""));
  EXPECT_FALSE(AuthService::verifyPassword("anything", "$2a$placeholder"));
}

TEST_F(AuthServiceTest, RejectsBadCredentialsAndMalformedTokens) {
  EXPECT_FALSE(auth_->login("ada@example.com", "incorrect-password"));
  EXPECT_FALSE(auth_->login("missing@example.com", "correct-password"));
  EXPECT_FALSE(auth_->validateSession("dev-token-user-1"));
  EXPECT_FALSE(auth_->validateSession(""));
  EXPECT_FALSE(auth_->validateSession(std::string(64, 'a')));
}

TEST_F(AuthServiceTest, StoresOnlyTheTokenHashAndRestoresSessionInAnotherService) {
  const auto session = auth_->login("ada@example.com", "correct-password");
  ASSERT_TRUE(session);
  EXPECT_EQ(session->token.size(), 64U);
  EXPECT_FALSE(database_.findSessionUser(session->token, now_));
  EXPECT_TRUE(database_.findSessionUser(AuthService::tokenHash(session->token), now_));
  AuthService restarted{database_, [this] { return now_; }};
  const auto user = restarted.validateSession(session->token);
  ASSERT_TRUE(user);
  EXPECT_EQ(user->id, "user-1");
  EXPECT_EQ(user->role, "admin");
  EXPECT_FALSE(user->toUser().toJson().contains("passwordHash"));
}

TEST_F(AuthServiceTest, SessionExpiresAtTheAbsoluteDeadline) {
  const auto session = auth_->login("ada@example.com", "correct-password");
  ASSERT_TRUE(session);
  now_ += 24 * 60 * 60 - 1;
  EXPECT_TRUE(auth_->validateSession(session->token));
  ++now_;
  EXPECT_FALSE(auth_->validateSession(session->token));
}

TEST_F(AuthServiceTest, LogoutRevokesOnlyTheCurrentSession) {
  const auto first = auth_->login("ada@example.com", "correct-password");
  const auto second = auth_->login("ada@example.com", "correct-password");
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_NE(first->token, second->token);
  EXPECT_TRUE(auth_->logout(first->token));
  EXPECT_FALSE(auth_->validateSession(first->token));
  EXPECT_TRUE(auth_->validateSession(second->token));
}

TEST_F(AuthServiceTest, PasswordRotationRevokesAllUserSessions) {
  const auto session = auth_->login("ada@example.com", "correct-password");
  ASSERT_TRUE(session);
  EXPECT_TRUE(database_.updatePasswordHash("ada@example.com",
                                           AuthService::hashPassword("replacement-password")));
  EXPECT_FALSE(auth_->validateSession(session->token));
  EXPECT_FALSE(auth_->login("ada@example.com", "correct-password"));
  EXPECT_TRUE(auth_->login("ada@example.com", "replacement-password"));
  EXPECT_FALSE(database_.updatePasswordHash("missing@example.com", "hash"));
}

TEST_F(AuthServiceTest, DoesNotIssueASessionUsingACredentialSnapshotFromBeforeRotation) {
  const auto user = database_.findUserByEmail("ada@example.com");
  ASSERT_TRUE(user);
  ASSERT_TRUE(
      database_.updatePasswordHash(user->email, AuthService::hashPassword("replacement-password")));
  EXPECT_FALSE(database_.saveSession({"old-token-hash", user->id, now_ + 60}, user->passwordHash));
}

TEST_F(AuthServiceTest, RejectsOutOfBoundsPasswordsDuringSetup) {
  EXPECT_THROW(AuthService::hashPassword("short"), std::invalid_argument);
  EXPECT_THROW(AuthService::hashPassword(std::string(1025, 'x')), std::invalid_argument);
}

TEST_F(AuthServiceTest, RegistrationCreatesASignedInMemberWhoIsNotAnAdministrator) {
  const auto result =
      auth_->registerUser("Grace", "  Grace@Example.COM ", "member-password", "house-1");
  ASSERT_EQ(result.status, RegisterStatus::Registered);
  ASSERT_TRUE(result.session);
  EXPECT_EQ(result.session->user.email, "grace@example.com");
  EXPECT_EQ(result.session->user.name, "Grace");
  EXPECT_EQ(result.session->user.role, "user");
  EXPECT_FALSE(result.session->user.toUser().is_admin());
  EXPECT_EQ(result.session->user.toUser().toJson().dump().find("passwordHash"), std::string::npos);

  const auto restored = auth_->validateSession(result.session->token);
  ASSERT_TRUE(restored);
  EXPECT_EQ(restored->id, result.session->user.id);
  EXPECT_NE(restored->id, "user-1");
  EXPECT_TRUE(auth_->login("grace@example.com", "member-password"));
  EXPECT_FALSE(auth_->login("grace@example.com", "another-password"));
}

TEST_F(AuthServiceTest, RegistrationStoresAnArgon2HashNeverThePassword) {
  ASSERT_EQ(auth_->registerUser("Grace", "grace@example.com", "member-password", "house-1").status,
            RegisterStatus::Registered);
  const auto stored = database_.findUserByEmail("grace@example.com");
  ASSERT_TRUE(stored);
  EXPECT_TRUE(stored->passwordHash.starts_with("$argon2id$"));
  EXPECT_EQ(stored->passwordHash.find("member-password"), std::string::npos);
}

TEST_F(AuthServiceTest, RegistrationRejectsAnExistingEmailIgnoringCase) {
  const auto duplicate = auth_->registerUser("Ada Two", "ADA@example.com", "member-password", "h");
  EXPECT_EQ(duplicate.status, RegisterStatus::EmailTaken);
  EXPECT_FALSE(duplicate.session);
  EXPECT_FALSE(auth_->login("ada@example.com", "member-password"));
  EXPECT_TRUE(auth_->login("ada@example.com", "correct-password"));
}

TEST_F(AuthServiceTest, RegistrationGivesEachAccountItsOwnId) {
  const auto first = auth_->registerUser("A", "a@example.com", "member-password", "house-1");
  const auto second = auth_->registerUser("B", "b@example.com", "member-password", "house-1");
  ASSERT_TRUE(first.session);
  ASSERT_TRUE(second.session);
  EXPECT_EQ(first.session->user.id.size(), 36U);
  EXPECT_NE(first.session->user.id, second.session->user.id);
}

class ProfileTest : public AuthServiceTest {
 protected:
  void SetUp() override {
    AuthServiceTest::SetUp();
    const auto result =
        auth_->registerUser("Grace", "grace@example.com", "member-password", "house-1");
    ASSERT_TRUE(result.session);
    member_ = result.session->user;
    token_ = result.session->token;
  }

  UserRecord member_;
  std::string token_;
};

TEST_F(ProfileTest, ANameChangeNeedsNoPasswordAndKeepsTheSession) {
  const auto result = auth_->updateProfile(member_, {.name = "Grace Hopper"});
  ASSERT_EQ(result.status, AccountChangeStatus::Changed);
  EXPECT_EQ(result.user->name, "Grace Hopper");
  EXPECT_FALSE(result.token);
  const auto stored = auth_->validateSession(token_);
  ASSERT_TRUE(stored);
  EXPECT_EQ(stored->name, "Grace Hopper");
  EXPECT_EQ(stored->email, "grace@example.com");
}

TEST_F(ProfileTest, ChangingTheEmailRequiresTheCurrentPasswordAndNormalizesIt) {
  const auto denied = auth_->updateProfile(member_, {.email = "new@example.com"});
  EXPECT_EQ(denied.status, AccountChangeStatus::WrongPassword);
  const auto wrong =
      auth_->updateProfile(member_, {.email = "new@example.com", .currentPassword = "nope-nope"});
  EXPECT_EQ(wrong.status, AccountChangeStatus::WrongPassword);
  EXPECT_TRUE(auth_->login("grace@example.com", "member-password"));

  const auto result = auth_->updateProfile(
      member_, {.email = " New@Example.COM ", .currentPassword = "member-password"});
  ASSERT_EQ(result.status, AccountChangeStatus::Changed);
  EXPECT_EQ(result.user->email, "new@example.com");
  EXPECT_FALSE(result.token);
  EXPECT_TRUE(auth_->validateSession(token_));
  EXPECT_FALSE(auth_->login("grace@example.com", "member-password"));
  EXPECT_TRUE(auth_->login("new@example.com", "member-password"));
}

TEST_F(ProfileTest, ResubmittingTheCurrentEmailNeedsNoPassword) {
  EXPECT_EQ(auth_->updateProfile(member_, {.name = "G", .email = "GRACE@example.com"}).status,
            AccountChangeStatus::Changed);
}

TEST_F(ProfileTest, RejectsAnEmailAnotherAccountUsesIgnoringCase) {
  const auto result = auth_->updateProfile(
      member_, {.email = "ADA@example.com", .currentPassword = "member-password"});
  EXPECT_EQ(result.status, AccountChangeStatus::EmailTaken);
  EXPECT_EQ(database_.findUserByEmail("grace@example.com")->name, "Grace");
}

TEST_F(ProfileTest, ChangingThePasswordRevokesOldSessionsAndIssuesAFreshOne) {
  const auto other = auth_->login("grace@example.com", "member-password");
  ASSERT_TRUE(other);
  const auto denied = auth_->updateProfile(
      member_, {.newPassword = "replacement-password", .currentPassword = "wrong-password"});
  EXPECT_EQ(denied.status, AccountChangeStatus::WrongPassword);
  EXPECT_TRUE(auth_->validateSession(token_));

  const auto result = auth_->updateProfile(
      member_, {.newPassword = "replacement-password", .currentPassword = "member-password"});
  ASSERT_EQ(result.status, AccountChangeStatus::Changed);
  ASSERT_TRUE(result.token);
  EXPECT_FALSE(auth_->validateSession(token_));
  EXPECT_FALSE(auth_->validateSession(other->token));
  EXPECT_TRUE(auth_->validateSession(*result.token));
  EXPECT_FALSE(auth_->login("grace@example.com", "member-password"));
  EXPECT_TRUE(auth_->login("grace@example.com", "replacement-password"));
  const auto stored = database_.findUserByEmail("grace@example.com");
  EXPECT_TRUE(stored->passwordHash.starts_with("$argon2id$"));
}

TEST_F(ProfileTest, TheAdministratorKeepsItsEmailButMayEditTheRest) {
  const auto admin = *database_.findUserByEmail("ada@example.com");
  EXPECT_EQ(auth_
                ->updateProfile(
                    admin, {.email = "other@example.com", .currentPassword = "correct-password"})
                .status,
            AccountChangeStatus::Forbidden);
  EXPECT_EQ(auth_->updateProfile(admin, {.name = "Ada L"}).status, AccountChangeStatus::Changed);
  EXPECT_EQ(auth_
                ->updateProfile(admin, {.newPassword = "replacement-password",
                                        .currentPassword = "correct-password"})
                .status,
            AccountChangeStatus::Changed);
  EXPECT_TRUE(auth_->login("ada@example.com", "replacement-password"));
}

TEST_F(ProfileTest, DeletionNeedsThePasswordAndRemovesTheAccountAndItsSessions) {
  EXPECT_EQ(auth_->deleteAccount(member_, "wrong-password"), AccountChangeStatus::WrongPassword);
  EXPECT_TRUE(auth_->validateSession(token_));

  EXPECT_EQ(auth_->deleteAccount(member_, "member-password"), AccountChangeStatus::Changed);
  EXPECT_FALSE(auth_->validateSession(token_));
  EXPECT_FALSE(auth_->login("grace@example.com", "member-password"));
  EXPECT_FALSE(database_.findUserByEmail("grace@example.com"));
  EXPECT_TRUE(auth_->login("ada@example.com", "correct-password"));
  EXPECT_TRUE(auth_->registerUser("Grace", "grace@example.com", "member-password", "h").session);
}

TEST_F(ProfileTest, TheAdministratorCannotBeDeleted) {
  const auto admin = *database_.findUserByEmail("ada@example.com");
  EXPECT_EQ(auth_->deleteAccount(admin, "correct-password"), AccountChangeStatus::Forbidden);
  EXPECT_TRUE(database_.findUserByEmail("ada@example.com"));
}

TEST(AuthFailureTest, ReportsAStorageFailureWithoutASession) {
  class FailingDatabase : public InMemoryDatabase {
   public:
    UserWriteStatus createUser(const UserRecord&, const std::string&) override {
      return UserWriteStatus::StorageError;
    }
  } database;

  database.connect();
  AuthService auth{database};
  const auto result = auth.registerUser("Grace", "grace@example.com", "member-password", "house-1");
  EXPECT_EQ(result.status, RegisterStatus::StorageError);
  EXPECT_FALSE(result.session);
}

TEST(AuthFailureTest, DoesNotIssueATokenWhenPersistenceFails) {
  class FailingDatabase : public InMemoryDatabase {
   public:
    bool saveSession(const SessionRecord&, const std::string&) override { return false; }
  } database;

  database.connect();
  database.addUser(
      {"user-1", "Ada", "ada@example.com", AuthService::hashPassword("correct-password"), "admin"});
  AuthService auth{database};
  EXPECT_FALSE(auth.login("ada@example.com", "correct-password"));
}

}  // namespace
}  // namespace homestr
