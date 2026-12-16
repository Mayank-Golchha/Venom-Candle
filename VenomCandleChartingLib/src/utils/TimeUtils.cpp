#include "utils/TimeUtils.h"

#include <cstdio>

#include "utils/Math.h"

namespace vc::timeutil {
namespace {

constexpr std::int64_t kNanosecondsPerSecond = 1'000'000'000LL;
constexpr std::int64_t kSecondsPerDay = 86'400LL;

const char* const kMonthNames[] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
};

} // namespace

CivilTime toCivil(TimestampNs timestampNs, int offsetMinutes)
{
    const std::int64_t localNs = timestampNs + static_cast<std::int64_t>(offsetMinutes) * 60LL * kNanosecondsPerSecond;
    const std::int64_t seconds = floorDiv(localNs, kNanosecondsPerSecond);
    const std::int64_t days = floorDiv(seconds, kSecondsPerDay);
    const std::int64_t secondOfDay = seconds - days * kSecondsPerDay;

    // Howard Hinnant's civil_from_days algorithm.
    const std::int64_t z = days + 719'468;
    const std::int64_t era = (z >= 0 ? z : z - 146'096) / 146'097;
    const std::int64_t dayOfEra = z - era * 146'097;
    const std::int64_t yearOfEra = (dayOfEra - dayOfEra / 1'460 + dayOfEra / 36'524 - dayOfEra / 146'096) / 365;
    std::int64_t year = yearOfEra + era * 400;
    const std::int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const std::int64_t monthPrime = (5 * dayOfYear + 2) / 153;
    const std::int64_t day = dayOfYear - (153 * monthPrime + 2) / 5 + 1;
    const std::int64_t month = monthPrime + (monthPrime < 10 ? 3 : -9);
    year += (month <= 2 ? 1 : 0);

    CivilTime civil;
    civil.year = static_cast<int>(year);
    civil.month = static_cast<int>(month);
    civil.day = static_cast<int>(day);
    civil.hour = static_cast<int>(secondOfDay / 3'600);
    civil.minute = static_cast<int>((secondOfDay / 60) % 60);
    civil.second = static_cast<int>(secondOfDay % 60);
    return civil;
}

std::string formatTime(TimestampNs timestampNs, int offsetMinutes)
{
    const CivilTime civil = toCivil(timestampNs, offsetMinutes);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", civil.hour, civil.minute);
    return std::string(buffer);
}

std::string formatDate(TimestampNs timestampNs, int offsetMinutes)
{
    const CivilTime civil = toCivil(timestampNs, offsetMinutes);
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%02d %s", civil.day, kMonthNames[civil.month - 1]);
    return std::string(buffer);
}

std::string formatDateTime(TimestampNs timestampNs, int offsetMinutes)
{
    const CivilTime civil = toCivil(timestampNs, offsetMinutes);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%02d %s %02d:%02d",
                  civil.day, kMonthNames[civil.month - 1], civil.hour, civil.minute);
    return std::string(buffer);
}

std::string formatMonthYear(TimestampNs timestampNs, int offsetMinutes)
{
    const CivilTime civil = toCivil(timestampNs, offsetMinutes);
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%s %d", kMonthNames[civil.month - 1], civil.year);
    return std::string(buffer);
}

std::string formatAxisLabel(TimestampNs timestampNs, TimestampNs visibleSpanNs, int offsetMinutes)
{
    constexpr TimestampNs kSixHours = 6LL * 3'600LL * kNanosecondsPerSecond;
    constexpr TimestampNs kFiveDays = 5LL * 86'400LL * kNanosecondsPerSecond;
    constexpr TimestampNs kFourHundredDays = 400LL * 86'400LL * kNanosecondsPerSecond;

    if (visibleSpanNs <= kSixHours) {
        return formatTime(timestampNs, offsetMinutes);
    }
    if (visibleSpanNs <= kFiveDays) {
        return formatDateTime(timestampNs, offsetMinutes);
    }
    if (visibleSpanNs <= kFourHundredDays) {
        return formatDate(timestampNs, offsetMinutes);
    }
    return formatMonthYear(timestampNs, offsetMinutes);
}

} // namespace vc::timeutil
