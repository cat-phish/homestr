#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "homestr/services/database.hpp"

namespace homestr {

struct LoginSession {
  std::string token;
  UserRecord user;
};

enum class RegisterStatus { Registered, EmailTaken, StorageError };

struct RegistrationResult {
  RegisterStatus status;
  std::optional<LoginSession> session = std::nullopt;
};

enum class AccountChangeStatus { Changed, WrongPassword, Forbidden, EmailTaken, StorageError };

// Requested profile edits; an unset field is left alone. `currentPassword` is
// required to change the email or the password.
struct ProfileChange {
  std::optional<std::string> name = std::nullopt;
  std::optional<std::string> email = std::nullopt;
  std::optional<std::string> newPassword = std::nullopt;
  std::string currentPassword = {};
};

struct ProfileResult {
  AccountChangeStatus status;
  std::optional<UserRecord> user = std::nullopt;
  // A password change revokes the user's sessions; this replaces the caller's.
  std::optional<std::string> token = std::nullopt;
};

class AuthService {
 public:
  using Clock = std::function<std::int64_t()>;
  explicit AuthService(Database& database, Clock clock = currentTime);
  static std::int64_t currentTime();
  static std::string hashPassword(const std::string& password);
  static bool verifyPassword(const std::string& password, const std::string& hash);
  static std::string tokenHash(const std::string& token);
  // Trims ASCII whitespace and lower-cases, the form in which emails are stored.
  static std::string normalizeEmail(const std::string& email);
  std::optional<LoginSession> login(const std::string& email, const std::string& password);
  // Creates a `user`-role member of `householdId` and signs it in. Inputs are
  // validated by the caller; the password is hashed here and never stored.
  RegistrationResult registerUser(const std::string& name, const std::string& email,
                                  const std::string& password, const std::string& householdId);
  // `user` is the authenticated account. The administrator's email is fixed and
  // the administrator cannot be deleted. Inputs are validated by the caller.
  ProfileResult updateProfile(const UserRecord& user, const ProfileChange& change);
  AccountChangeStatus deleteAccount(const UserRecord& user, const std::string& currentPassword);
  std::optional<UserRecord> validateSession(const std::string& token);
  std::optional<UserRecord> validateHash(const std::string& hash);
  bool logout(const std::string& token);

 private:
  Database& database_;
  Clock clock_;
  std::string dummyHash_;
};

}  // namespace homestr
