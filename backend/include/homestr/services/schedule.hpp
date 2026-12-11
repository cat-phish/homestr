#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace homestr {

class Schedule {
 public:
  static std::int64_t now();
  static bool valid(const nlohmann::json& trigger);
  static bool due(const nlohmann::json& trigger, std::int64_t instant);
  static std::optional<std::int64_t> next(const nlohmann::json& trigger, std::int64_t after);
  static std::string format(std::int64_t instant);

  // Stamps `trigger["timer"]["startedAt"]` (a no-op for other triggers). The
  // start is kept from `previous` when it has the same timer mode and length, so
  // editing a routine does not restart its timer; otherwise it is `now`. Pass
  // nullptr to restart. A client-sent `startedAt` is always overwritten.
  static void stampTimer(nlohmann::json& trigger, const nlohmann::json* previous, std::int64_t now);
};

}  // namespace homestr
