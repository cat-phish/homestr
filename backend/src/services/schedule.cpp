#include "homestr/services/schedule.hpp"

#include <bitset>
#include <cctype>
#include <chrono>
#include <cmath>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>

#include <croncpp.h>
#include <date/tz.h>

namespace homestr {
namespace {

using namespace std::chrono;

constexpr auto SOLAR_SEARCH_WINDOW = date::days{366};
constexpr double RAD_PER_DEGREE = std::numbers::pi / 180.0;

struct SolarPosition {
  double declination;
  double equationMinutes;
};

SolarPosition solarPosition(double epochSeconds) {
  // https://aa.usno.navy.mil/faq/sun_approx (days from 2000-01-01 at noon UTC).
  const double days = (epochSeconds - 946728000.0) / 86400.0;
  const double anomaly = RAD_PER_DEGREE * (357.529 + 0.98560028 * days);
  const double meanLongitude = 280.459 + 0.98564736 * days;
  const double longitude =
      RAD_PER_DEGREE * (meanLongitude + 1.915 * std::sin(anomaly) + 0.020 * std::sin(2 * anomaly));
  const double obliquity = RAD_PER_DEGREE * (23.439 - 0.00000036 * days);
  const double rightAscension =
      std::atan2(std::cos(obliquity) * std::sin(longitude), std::cos(longitude)) / RAD_PER_DEGREE;
  return {std::asin(std::sin(obliquity) * std::sin(longitude)),
          4 * std::remainder(meanLongitude - rightAscension, 360.0)};
}

double boundedNumber(const nlohmann::json& value, double minimum, double maximum) {
  if (value.is_number()) {
    const double number = value.get<double>();
    if (number >= minimum && number <= maximum) {
      return number;
    }
  }
  throw std::invalid_argument("Solar setting outside range");
}

struct SolarSchedule {
  const date::time_zone* zone;
  std::bitset<7> weekdays;
  minutes offset;
  bool sunrise;
  double latitude;
  double longitude;

  explicit SolarSchedule(const nlohmann::json& trigger) {
    const auto& solar = trigger.at("solar");
    const auto event = solar.at("event").get<std::string>();
    const auto& offsetValue = solar.at("offsetMinutes");
    const auto& days = solar.at("weekdays");
    if (trigger.contains("cron") || (event != "sunrise" && event != "sunset") ||
        !offsetValue.is_number_integer() || !days.is_array() || days.empty() || days.size() > 7) {
      throw std::invalid_argument("Invalid solar schedule");
    }
    sunrise = event == "sunrise";
    offset = minutes{static_cast<int>(boundedNumber(offsetValue, -1440, 1440))};
    latitude = RAD_PER_DEGREE * boundedNumber(solar.at("latitude"), -90, 90);
    longitude = boundedNumber(solar.at("longitude"), -180, 180);
    zone = date::locate_zone(trigger.at("timezone").get<std::string>());
    for (const auto& day : days) {
      if (!day.is_number_integer()) {
        throw std::invalid_argument("Invalid solar weekday");
      }
      const auto index = static_cast<std::size_t>(boundedNumber(day, 0, 6));
      if (weekdays.test(index)) {
        throw std::invalid_argument("Duplicate solar weekday");
      }
      weekdays.set(index);
    }
  }

  std::optional<date::sys_time<duration<double>>> eventOn(date::sys_days day, bool morning) const {
    const double meanNoon =
        duration<double>(day.time_since_epoch()).count() + (720 - 4 * longitude) * 60;
    const auto apparent = [](double mean) {
      return mean - solarPosition(mean).equationMinutes * 60;
    };
    // Check both halves because seasonal horizon crossings at the poles can occur at any hour.
    double begin = apparent(meanNoon - (morning ? 43200 : 0));
    double end = apparent(meanNoon + (morning ? 0 : 43200));
    const auto crossing = [&](double time) {
      const auto position = solarPosition(time);
      const double hourAngle =
          RAD_PER_DEGREE * ((time - meanNoon) / 240 + position.equationMinutes / 4);
      const double altitude =
          std::sin(latitude) * std::sin(position.declination) +
          std::cos(latitude) * std::cos(position.declination) * std::cos(hourAngle);
      // The horizon includes the radius of the Sun and standard atmospheric refraction.
      const double aboveHorizon = altitude - std::cos(90.833 * RAD_PER_DEGREE);
      return sunrise ? aboveHorizon : -aboveHorizon;
    };
    if (crossing(begin) >= 0 || crossing(end) < 0) {
      return std::nullopt;
    }
    while (end - begin > 0.1) {
      const double middle = (begin + end) / 2;
      if (crossing(middle) < 0) {
        begin = middle;
      } else {
        end = middle;
      }
    }
    return date::sys_time<duration<double>>{duration<double>{(begin + end) / 2}};
  }

  std::optional<std::int64_t> next(date::sys_seconds after, date::sys_seconds through) const {
    // A nominal solar day can place the UTC event on either neighboring date.
    const auto first = date::floor<date::days>(after - offset) - date::days{1};
    const auto last = date::floor<date::days>(through - offset) + date::days{1};
    for (auto day = first; day <= last; day += date::days{1}) {
      for (const bool morning : {true, false}) {
        const auto event = eventOn(day, morning);
        if (!event) {
          continue;
        }
        const auto localDate =
            date::floor<date::days>(zone->to_local(date::floor<seconds>(*event)));
        const auto run = date::round<minutes>(*event + offset);
        if (run > after && run <= through && weekdays.test(date::weekday{localDate}.c_encoding())) {
          return duration_cast<seconds>(run.time_since_epoch()).count();
        }
      }
    }
    return std::nullopt;
  }
};

struct ParsedSchedule {
  std::bitset<60> minutes;
  std::bitset<24> hours;
  std::bitset<31> days;
  std::bitset<12> months;
  std::bitset<7> weekdays;
  const date::time_zone* zone;

  explicit ParsedSchedule(const nlohmann::json& trigger) {
    const std::string expression = trigger.at("cron").get<std::string>();
    if (expression.empty() || expression.size() > 256) {
      throw std::invalid_argument("Invalid cron");
    }
    std::istringstream fields(expression);
    std::string field;
    int count = 0;
    while (fields >> field) {
      ++count;
      for (std::size_t index = 0; index < field.size();) {
        if (std::isdigit(static_cast<unsigned char>(field[index])) != 0) {
          std::size_t end = index;
          while (end < field.size() && std::isdigit(static_cast<unsigned char>(field[end])) != 0) {
            ++end;
          }
          // Prevent croncpp's uint8 conversion from wrapping oversized values.
          if (std::stoul(field.substr(index, end - index)) > 60 ||
              (index > 0 && field[index - 1] == '/' &&
               std::stoul(field.substr(index, end - index)) == 0)) {
            throw std::invalid_argument("Invalid cron value");
          }
          index = end;
        } else {
          if (std::string{"*,-/"}.find(field[index]) == std::string::npos) {
            throw std::invalid_argument("Invalid cron character");
          }
          ++index;
        }
      }
    }
    if (count != 5) {
      throw std::invalid_argument("Use five cron fields");
    }
    const auto parsed = cron::make_cron("0 " + expression);
    std::istringstream bits(cron::to_string(parsed));
    std::string seconds;
    bits >> seconds >> minutes >> hours >> days >> months >> weekdays;
    zone = date::locate_zone(trigger.value("timezone", std::string{"UTC"}));
  }

  bool matches(date::local_days day) const {
    const date::year_month_day calendar{day};
    return months.test(static_cast<unsigned>(calendar.month()) - 1) &&
           days.test(static_cast<unsigned>(calendar.day()) - 1) &&
           weekdays.test(date::weekday{day}.c_encoding());
  }
};

constexpr std::int64_t MAX_TIMER_MINUTES = 30 * 24 * 60;

// A timer counts elapsed time from `startedAt` (rounded up to a whole minute),
// so, unlike clock and solar schedules, it has no timezone or weekdays.
struct TimerSchedule {
  bool once;
  std::int64_t period;  // seconds
  std::int64_t anchor;  // UTC epoch seconds, a whole minute

  explicit TimerSchedule(const nlohmann::json& trigger) {
    const auto& timer = trigger.at("timer");
    if (!timer.is_object() || trigger.contains("cron") || trigger.contains("solar") ||
        trigger.contains("timezone")) {
      throw std::invalid_argument("Invalid timer schedule");
    }
    const auto& mode = timer.at("mode");
    if (!mode.is_string() || (mode != "once" && mode != "interval")) {
      throw std::invalid_argument("Invalid timer mode");
    }
    once = mode == "once";
    const auto& minutesValue = timer.at("minutes");
    const auto& startedAt = timer.at("startedAt");
    if (!minutesValue.is_number_integer() || !startedAt.is_number_integer() ||
        minutesValue.get<std::int64_t>() < 1 ||
        minutesValue.get<std::int64_t>() > MAX_TIMER_MINUTES ||
        startedAt.get<std::int64_t>() <= 0) {
      throw std::invalid_argument("Invalid timer length or start");
    }
    period = minutesValue.get<std::int64_t>() * 60;
    anchor = (startedAt.get<std::int64_t>() + 59) / 60 * 60;
  }

  std::optional<std::int64_t> next(std::int64_t after) const {
    const std::int64_t first = anchor + period;
    if (after < first) {
      return first;
    }
    if (once) {
      return std::nullopt;
    }
    return anchor + ((after - anchor) / period + 1) * period;
  }

  bool due(std::int64_t minute) const {
    const std::int64_t first = anchor + period;
    return once ? minute == first : minute >= first && (minute - anchor) % period == 0;
  }
};

}  // namespace

std::int64_t Schedule::now() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string Schedule::format(std::int64_t instant) {
  return date::format("%FT%TZ", date::sys_seconds{std::chrono::seconds{instant}});
}

void Schedule::stampTimer(nlohmann::json& trigger, const nlohmann::json* previous,
                          std::int64_t now) {
  if (!trigger.is_object() || !trigger.contains("timer") || !trigger.at("timer").is_object()) {
    return;
  }
  auto& timer = trigger["timer"];
  std::int64_t startedAt = now;
  if (previous != nullptr && previous->is_object() && previous->contains("timer") &&
      previous->at("timer").is_object()) {
    const auto& old = previous->at("timer");
    if (old.contains("mode") && old.contains("minutes") && old.contains("startedAt") &&
        old.at("mode") == timer.value("mode", nlohmann::json{}) &&
        old.at("minutes") == timer.value("minutes", nlohmann::json{}) &&
        old.at("startedAt").is_number_integer()) {
      startedAt = old.at("startedAt").get<std::int64_t>();
    }
  }
  timer["startedAt"] = startedAt;
}

bool Schedule::valid(const nlohmann::json& trigger) {
  if (trigger.contains("timer")) {
    try {
      static_cast<void>(TimerSchedule{trigger});
      return true;
    } catch (const std::exception&) {
      return false;
    }
  }
  if (trigger.contains("solar")) {
    try {
      static_cast<void>(SolarSchedule{trigger});
      return true;
    } catch (const std::exception&) {
      return false;
    }
  }
  return next(trigger, now()).has_value();
}

bool Schedule::due(const nlohmann::json& trigger, std::int64_t instant) {
  try {
    const auto minute =
        date::floor<std::chrono::minutes>(date::sys_seconds{std::chrono::seconds{instant}});
    if (trigger.contains("timer")) {
      return TimerSchedule{trigger}.due(minute.time_since_epoch().count() * 60);
    }
    if (trigger.contains("solar")) {
      return SolarSchedule{trigger}.next(minute - seconds{1}, minute).has_value();
    }
    const ParsedSchedule parsed{trigger};
    const auto local = parsed.zone->to_local(minute);
    const auto day = date::floor<date::days>(local);
    const date::hh_mm_ss time{local - day};
    return parsed.matches(day) &&
           parsed.hours.test(static_cast<std::size_t>(time.hours().count())) &&
           parsed.minutes.test(static_cast<std::size_t>(time.minutes().count())) &&
           parsed.zone->to_sys(local, date::choose::earliest) == minute;
  } catch (const std::exception&) {
    return false;
  }
}

std::optional<std::int64_t> Schedule::next(const nlohmann::json& trigger, std::int64_t after) {
  try {
    const auto instant = date::sys_seconds{seconds{after}};
    if (trigger.contains("timer")) {
      return TimerSchedule{trigger}.next(after);
    }
    if (trigger.contains("solar")) {
      return SolarSchedule{trigger}.next(instant, instant + SOLAR_SEARCH_WINDOW);
    }
    const ParsedSchedule parsed{trigger};
    const auto local = parsed.zone->to_local(instant);
    const auto firstDay = date::floor<date::days>(local);
    for (int offset = 0; offset <= 366 * 5; ++offset) {
      const auto day = firstDay + date::days{offset};
      if (!parsed.matches(day)) {
        continue;
      }
      for (std::size_t hour = 0; hour < 24; ++hour) {
        if (!parsed.hours.test(hour)) {
          continue;
        }
        for (std::size_t minute = 0; minute < 60; ++minute) {
          if (!parsed.minutes.test(minute)) {
            continue;
          }
          const auto candidate = day + std::chrono::hours{static_cast<int>(hour)} +
                                 std::chrono::minutes{static_cast<int>(minute)};
          if (parsed.zone->get_info(candidate).result == date::local_info::nonexistent) {
            continue;
          }
          const auto utc = parsed.zone->to_sys(candidate, date::choose::earliest);
          const auto epoch =
              std::chrono::duration_cast<std::chrono::seconds>(utc.time_since_epoch()).count();
          if (epoch > after) {
            return epoch;
          }
        }
      }
    }
  } catch (const std::exception&) {
  }
  return std::nullopt;
}

}  // namespace homestr
