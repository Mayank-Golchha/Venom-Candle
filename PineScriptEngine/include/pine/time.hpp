#pragma once

#include <chrono>
#include <cstdint>

namespace pine {

struct UtcDateTime {
    int year = 1970;
    unsigned month = 1;
    unsigned day = 1;
    int hour = 0;
    int minute = 0;
    int second = 0;
    unsigned weekday = 4; // Sunday = 0; 1970-01-01 was Thursday.
};

[[nodiscard]] inline UtcDateTime utcDateTime(std::int64_t epochSeconds) noexcept {
    using namespace std::chrono;
    const sys_seconds point{seconds{epochSeconds}};
    const sys_days dayPoint = floor<days>(point);
    const year_month_day date{dayPoint};
    const hh_mm_ss timeOfDay{point - dayPoint};
    return {static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
            static_cast<unsigned>(date.day()), static_cast<int>(timeOfDay.hours().count()),
            static_cast<int>(timeOfDay.minutes().count()),
            static_cast<int>(timeOfDay.seconds().count()),
            static_cast<unsigned>(weekday{dayPoint}.c_encoding())};
}

[[nodiscard]] inline std::int64_t utcEpochSeconds(int year, unsigned month, unsigned day,
                                                  int hour = 0, int minute = 0,
                                                  int second = 0) noexcept {
    using namespace std::chrono;
    const year_month_day date{std::chrono::year{year}, std::chrono::month{month},
                              std::chrono::day{day}};
    if (!date.ok()) return 0;
    return duration_cast<seconds>(sys_days{date}.time_since_epoch()).count() +
           static_cast<std::int64_t>(hour) * 3600 + static_cast<std::int64_t>(minute) * 60 + second;
}

} // namespace pine
