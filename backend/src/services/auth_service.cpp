#include "homestr/services/auth_service.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <stdexcept>
#include <utility>

#include <sodium.h>

namespace homestr {
namespace {

void initializeSodium() {
  static const int initialized = sodium_init();
  if (initialized < 0) {
    throw std::runtime_error("Could not initialize cryptography");
  }
}

std::string hex(const unsigned char* data, std::size_t size) {
  std::string result(size * 2 + 1, '\0');
  sodium_bin2hex(result.data(), result.size(), data, size);
  result.pop_back();
  return result;
}

// Random (version 4) UUID in the 36-character form `users.id` holds.
std::string newUuid() {
  initializeSodium();
  std::array<unsigned char, 16> bytes{};
  randombytes_buf(bytes.data(), bytes.size());
  bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0F) | 0x40);
  bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3F) | 0x80);
  const std::string digits = hex(bytes.data(), bytes.size());
  return digits.substr(0, 8) + '-' + digits.substr(8, 4) + '-' + digits.substr(12, 4) + '-' +
         digits.substr(16, 4) + '-' + digits.substr(20);
}

}  // namespace

AuthService::AuthService(Database& database, Clock clock)
    : database_(database),
      clock_(std::move(clock)),
      dummyHash_(hashPassword("unused-dummy-password")) {}

std::int64_t AuthService::currentTime() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string AuthService::hashPassword(const std::string& password) {
  initializeSodium();
  if (password.size() < 8 || password.size() > 1024) {
    throw std::invalid_argument("Password must contain 8 to 1024 bytes");
  }
  std::array<char, crypto_pwhash_STRBYTES> hash{};
  if (crypto_pwhash_str_alg(hash.data(), password.data(), password.size(),
                            crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
                            crypto_pwhash_ALG_ARGON2ID13) != 0) {
    throw std::runtime_error("Could not hash password");
  }
  return hash.data();
}

bool AuthService::verifyPassword(const std::string& password, const std::string& hash) {
  initializeSodium();
  return !password.empty() && password.size() <= 1024 && hash.starts_with("$argon2id$") &&
         hash.find('\0') == std::string::npos &&
         crypto_pwhash_str_verify(hash.c_str(), password.data(), password.size()) == 0;
}

std::string AuthService::tokenHash(const std::string& token) {
  initializeSodium();
  std::array<unsigned char, crypto_hash_sha256_BYTES> hash{};
  crypto_hash_sha256(hash.data(), reinterpret_cast<const unsigned char*>(token.data()),
                     token.size());
  return hex(hash.data(), hash.size());
}

std::string AuthService::normalizeEmail(const std::string& email) {
  const auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
  const auto first = std::find_if_not(email.begin(), email.end(), isSpace);
  const auto last = std::find_if_not(email.rbegin(), email.rend(), isSpace).base();
  std::string normalized(first, std::max(first, last));
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return normalized;
}

RegistrationResult AuthService::registerUser(const std::string& name, const std::string& email,
                                             const std::string& password,
                                             const std::string& householdId) {
  UserRecord user;
  user.id = newUuid();
  user.name = name;
  user.email = normalizeEmail(email);
  user.passwordHash = hashPassword(password);
  user.role = "user";
  switch (database_.createUser(user, householdId)) {
    case UserWriteStatus::Saved:
      break;
    case UserWriteStatus::EmailTaken:
      return {RegisterStatus::EmailTaken};
    case UserWriteStatus::NotFound:
    case UserWriteStatus::StorageError:
      return {RegisterStatus::StorageError};
  }
  // The account exists now, so a failed sign-in is a storage error the user can
  // recover from by logging in.
  auto session = login(user.email, password);
  if (!session) {
    return {RegisterStatus::StorageError};
  }
  return {RegisterStatus::Registered, std::move(session)};
}

ProfileResult AuthService::updateProfile(const UserRecord& user, const ProfileChange& change) {
  UserRecord updated = user;
  if (change.name) {
    updated.name = *change.name;
  }
  if (change.email) {
    updated.email = normalizeEmail(*change.email);
  }
  const bool emailChanged = updated.email != user.email;
  if (user.role == "admin" && emailChanged) {
    return {AccountChangeStatus::Forbidden};
  }
  if ((emailChanged || change.newPassword) &&
      !verifyPassword(change.currentPassword, user.passwordHash)) {
    return {AccountChangeStatus::WrongPassword};
  }
  if (change.newPassword) {
    updated.passwordHash = hashPassword(*change.newPassword);
  }
  switch (database_.updateUser(updated, change.newPassword.has_value())) {
    case UserWriteStatus::Saved:
      break;
    case UserWriteStatus::EmailTaken:
      return {AccountChangeStatus::EmailTaken};
    case UserWriteStatus::NotFound:
    case UserWriteStatus::StorageError:
      return {AccountChangeStatus::StorageError};
  }
  ProfileResult result{AccountChangeStatus::Changed, updated};
  if (change.newPassword) {
    // Every session was revoked with the old password; sign the caller back in.
    if (auto session = login(updated.email, *change.newPassword)) {
      result.token = std::move(session->token);
    }
  }
  return result;
}

AccountChangeStatus AuthService::deleteAccount(const UserRecord& user,
                                               const std::string& currentPassword) {
  if (user.role == "admin") {
    return AccountChangeStatus::Forbidden;
  }
  if (!verifyPassword(currentPassword, user.passwordHash)) {
    return AccountChangeStatus::WrongPassword;
  }
  switch (database_.deleteUser(user.id)) {
    case UserWriteStatus::Saved:
    case UserWriteStatus::NotFound:  // already gone
      return AccountChangeStatus::Changed;
    case UserWriteStatus::EmailTaken:
    case UserWriteStatus::StorageError:
      break;
  }
  return AccountChangeStatus::StorageError;
}

std::optional<LoginSession> AuthService::login(const std::string& email,
                                               const std::string& password) {
  const auto user = database_.findUserByEmail(email);
  // Use a real hash for unknown/unconfigured accounts to avoid a cheap timing distinction.
  const std::string& hash =
      user && user->passwordHash.starts_with("$argon2id$") ? user->passwordHash : dummyHash_;
  const bool verified = verifyPassword(password, hash);
  if (!user || hash == dummyHash_ || !verified) {
    return std::nullopt;
  }
  std::array<unsigned char, 32> bytes{};
  randombytes_buf(bytes.data(), bytes.size());
  const std::string token = hex(bytes.data(), bytes.size());
  if (!database_.saveSession({tokenHash(token), user->id, clock_() + 24 * 60 * 60},
                             user->passwordHash)) {
    return std::nullopt;
  }
  return LoginSession{token, *user};
}

std::optional<UserRecord> AuthService::validateSession(const std::string& token) {
  if (token.size() != 64 || !std::all_of(token.begin(), token.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      })) {
    return std::nullopt;
  }
  return validateHash(tokenHash(token));
}

std::optional<UserRecord> AuthService::validateHash(const std::string& hash) {
  return database_.findSessionUser(hash, clock_());
}

bool AuthService::logout(const std::string& token) {
  return database_.deleteSession(tokenHash(token));
}

}  // namespace homestr
