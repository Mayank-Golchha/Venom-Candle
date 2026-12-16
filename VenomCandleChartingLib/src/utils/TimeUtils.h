#pragma once

#include <string>

#include "data/Tick.h"

namespace vc::timeutil {

struct CivilTime {
    int year = 1970;
    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
    int second = 0;
};

// Converts a UTC nanosecond timestamp into a civil time using a fixed offset.
// The implementation is platform independent (no OS date/time APIs).
CivilTime toCivil(TimestampNs timestampNs, int offsetMinutes);

std::string formatTime(TimestampNs timestampNs, int offsetMinutes);          // 14:35
std::string formatDate(TimestampNs timestampNs, int offsetMinutes);          // 12 Mar
std::string formatDateTime(TimestampNs timestampNs, int offsetMinutes);      // 12 Mar 14:35
std::string formatMonthYear(TimestampNs timestampNs, int offsetMinutes);     // Mar 2026

// Picks a readable label format for a visible time span.
std::string formatAxisLabel(TimestampNs timestampNs, TimestampNs visibleSpanNs, int offsetMinutes);

} // namespace vc::timeutil
