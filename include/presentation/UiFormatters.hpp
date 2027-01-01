#pragma once

#include "Result.hpp"

#include <cstdint>
#include <string>
#include <chrono>

namespace Presentation::UiFormatters
{
std::string formatBytes(std::int64_t bytes, bool speed = false);
std::string formatRate(std::int64_t bytesPerSecond);
Result parseSpeedLimit(const std::string &value, int &bytesPerSecond);
std::string formatSpeedLimit(std::int64_t bytesPerSecond);
std::string formatProgress(float progress);
// Two units at most, such as "3 h 20 min".
std::string formatDuration(std::int64_t seconds);
// Empty when the remaining time is unknown.
std::string formatEta(std::int64_t seconds);
std::string formatUnixDate(std::int64_t unixTime);
std::string formatDateTime(std::int64_t unixTime);
// Uploaded over downloaded data, with two decimals.
std::string formatShareRatio(double ratio);
// Share ratios are stored in percent: "1.5" is 150.
Result parseShareRatio(const std::string &value, int &percent);
std::string formatShareRatioLimit(int percent);
// Time of day as "HH:MM", in minutes since midnight.
Result parseTimeOfDay(const std::string &value, int &minutes);
std::string formatTimeOfDay(int minutes);
// The failure message starts with the name of the field.
Result parseWholeNumber(const std::string &name, const std::string &value, int minimum, int maximum, int &number);
std::string formatRatio(int numerator, int denominator);
std::string formatCount(std::int64_t count);
std::string formatTimestamp(const std::chrono::system_clock::time_point &time);
std::string torrentStateToString(int state, bool paused, bool finished);
} // namespace Presentation::UiFormatters
