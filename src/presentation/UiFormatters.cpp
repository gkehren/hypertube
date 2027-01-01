#include "presentation/UiFormatters.hpp"

#include "StringUtils.hpp"
#include "SystemUtils.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <limits>
#include <cctype>

namespace Presentation::UiFormatters
{
std::string formatBytes(std::int64_t bytes, bool speed)
{
	char buffer[64]{};
	Utils::formatBytes(bytes < 0 ? 0 : static_cast<std::size_t>(bytes), speed, buffer, sizeof(buffer));
	return buffer;
}

std::string formatRate(std::int64_t bytesPerSecond)
{
	return formatBytes(bytesPerSecond, true);
}

Result parseSpeedLimit(const std::string &value, int &bytesPerSecond)
{
	const auto first = value.find_first_not_of(" \t\r\n");
	if (first == std::string::npos)
		return Result::Failure("Write a speed, or 0 for no limit", ResultCode::InvalidInput);
	const auto last = value.find_last_not_of(" \t\r\n");
	const std::string trimmed = value.substr(first, last - first + 1);

	std::size_t numberLength = 0;
	double number = 0.0;
	try
	{
		number = std::stod(trimmed, &numberLength);
	}
	catch (...)
	{
		return Result::Failure("Write a speed such as 500 KB/s, or 0 for no limit", ResultCode::InvalidInput);
	}
	if (!std::isfinite(number) || number < 0.0)
		return Result::Failure("A speed cannot be negative. Write 0 for no limit", ResultCode::InvalidInput);

	std::string unit = trimmed.substr(numberLength);
	unit.erase(std::remove_if(unit.begin(), unit.end(), [](unsigned char character) {
		return std::isspace(character) != 0;
	}), unit.end());
	std::transform(unit.begin(), unit.end(), unit.begin(), [](unsigned char character) {
		return static_cast<char>(std::tolower(character));
	});

	// The interface writes KB for 1024 bytes everywhere, so KB and KiB are the
	// same here. Anything else would change a value copied from the window.
	if (unit.ends_with("/s"))
		unit.resize(unit.size() - 2);
	double multiplier = 1.0;
	if (unit.empty() || unit == "b")
		multiplier = 1.0;
	else if (unit == "k" || unit == "kb" || unit == "kib")
		multiplier = 1024.0;
	else if (unit == "m" || unit == "mb" || unit == "mib")
		multiplier = 1024.0 * 1024.0;
	else if (unit == "g" || unit == "gb" || unit == "gib")
		multiplier = 1024.0 * 1024.0 * 1024.0;
	else
		return Result::Failure("Write a speed in B/s, KB/s, MB/s or GB/s", ResultCode::InvalidInput);

	const double scaled = number * multiplier;
	if (!std::isfinite(scaled) || scaled > static_cast<double>(std::numeric_limits<int>::max()))
		return Result::Failure("Speed limit is larger than the supported maximum of 2147483647 B/s",
			ResultCode::InvalidInput);
	const auto rounded = std::llround(scaled);
	if (rounded > std::numeric_limits<int>::max())
		return Result::Failure("Speed limit is larger than the supported maximum of 2147483647 B/s",
			ResultCode::InvalidInput);
	bytesPerSecond = static_cast<int>(rounded);
	return Result::Success();
}

std::string formatSpeedLimit(std::int64_t bytesPerSecond)
{
	const std::int64_t value = std::max<std::int64_t>(0, bytesPerSecond);
	if (value == 0)
		return "0";

	double amount = static_cast<double>(value);
	const char *unit = "B/s";
	std::int64_t unitMultiplier = 1;
	if (value >= 1024LL * 1024LL * 1024LL)
	{
		amount /= 1024.0 * 1024.0 * 1024.0;
		unit = "GB/s";
		unitMultiplier = 1024LL * 1024LL * 1024LL;
	}
	else if (value >= 1024LL * 1024LL)
	{
		amount /= 1024.0 * 1024.0;
		unit = "MB/s";
		unitMultiplier = 1024LL * 1024LL;
	}
	else if (value >= 1024)
	{
		amount /= 1024.0;
		unit = "KB/s";
		unitMultiplier = 1024;
	}

	const int precision = amount >= 10.0 ? 0 : 1;
	const auto displayedAmount = std::llround(amount * std::pow(10.0, precision))
		/ std::pow(10.0, precision);
	if (unitMultiplier > 1 && std::llround(displayedAmount * static_cast<double>(unitMultiplier)) > std::numeric_limits<int>::max())
		return std::to_string(value) + " B/s";

	std::ostringstream output;
	output << std::fixed << std::setprecision(precision) << amount;
	std::string formatted = output.str();
	while (formatted.size() > 1 && formatted.ends_with('0') && formatted.find('.') != std::string::npos)
		formatted.pop_back();
	if (!formatted.empty() && formatted.back() == '.')
		formatted.pop_back();
	return formatted + " " + unit;
}

std::string formatProgress(float progress)
{
	const float clamped = std::clamp(progress, 0.0f, 1.0f);
	char buffer[32]{};
	std::snprintf(buffer, sizeof(buffer), "%.1f%%", clamped * 100.0f);
	return buffer;
}

std::string formatDuration(std::int64_t seconds)
{
	constexpr std::int64_t minute = 60;
	constexpr std::int64_t hour = 60 * minute;
	constexpr std::int64_t day = 24 * hour;
	const auto pair = [seconds](std::int64_t unit, const char *name, std::int64_t part, const char *partName)
	{
		std::string text = std::to_string(seconds / unit) + name;
		if (const std::int64_t rest = seconds % unit / part; rest > 0)
			text += " " + std::to_string(rest) + partName;
		return text;
	};
	seconds = std::max<std::int64_t>(0, seconds);
	if (seconds >= 100 * day)
		return std::to_string(seconds / day) + " d";
	if (seconds >= day)
		return pair(day, " d", hour, " h");
	if (seconds >= hour)
		return pair(hour, " h", minute, " min");
	if (seconds >= minute)
		return std::to_string(seconds / minute) + " min";
	return std::to_string(seconds) + " s";
}

std::string formatEta(std::int64_t seconds)
{
	return seconds < 0 ? std::string() : formatDuration(seconds);
}

std::string formatDateTime(std::int64_t unixTime)
{
	std::tm local{};
	if (unixTime <= 0 || !Utils::SystemUtils::getLocalTime(static_cast<std::time_t>(unixTime), local))
		return {};
	char buffer[32]{};
	return std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &local) == 0 ? std::string() : std::string(buffer);
}

std::string formatShareRatio(double ratio)
{
	if (std::isinf(ratio))
		return "∞";
	char buffer[32]{};
	std::snprintf(buffer, sizeof(buffer), "%.2f", std::isfinite(ratio) ? std::max(0.0, ratio) : 0.0);
	return buffer;
}

Result parseShareRatio(const std::string &value, int &percent)
{
	constexpr double maximum = 100.0;
	double ratio = -1.0;
	std::size_t length = 0;
	try
	{
		ratio = std::stod(value, &length);
	}
	catch (...)
	{
		length = 0;
	}
	if (length == 0 || value.find_first_not_of(" \t", length) != std::string::npos
		|| !std::isfinite(ratio) || ratio < 0.0 || ratio > maximum)
		return Result::Failure("The ratio must be a number from 0 to 100, such as 1.5", ResultCode::InvalidInput);
	percent = static_cast<int>(std::lround(ratio * 100.0));
	return Result::Success();
}

std::string formatShareRatioLimit(int percent)
{
	percent = std::max(0, percent);
	std::string text = std::to_string(percent / 100);
	if (const int rest = percent % 100; rest > 0)
	{
		text += rest < 10 ? ".0" : ".";
		text += std::to_string(rest % 10 == 0 ? rest / 10 : rest);
	}
	return text;
}

Result parseTimeOfDay(const std::string &value, int &minutes)
{
	const Result failure = Result::Failure("Times must look like 23:30", ResultCode::InvalidInput);
	const auto separator = value.find(':');
	if (separator == std::string::npos)
		return failure;
	int hour = 0;
	int minute = 0;
	if (!parseWholeNumber("Hour", value.substr(0, separator), 0, 24, hour)
		|| !parseWholeNumber("Minute", value.substr(separator + 1), 0, 59, minute)
		|| value.size() - separator - 1 != 2 || (hour == 24 && minute != 0))
		return failure;
	minutes = hour % 24 * 60 + minute;
	return Result::Success();
}

std::string formatTimeOfDay(int minutes)
{
	constexpr int minutesPerDay = 24 * 60;
	minutes = (minutes % minutesPerDay + minutesPerDay) % minutesPerDay;
	char buffer[16]{};
	std::snprintf(buffer, sizeof(buffer), "%02d:%02d", minutes / 60, minutes % 60);
	return buffer;
}

Result parseWholeNumber(const std::string &name, const std::string &value, int minimum, int maximum, int &number)
{
	int parsed = 0;
	const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
	if (error != std::errc{} || end != value.data() + value.size() || parsed < minimum || parsed > maximum)
		return Result::Failure(name + " must be a whole number from " + std::to_string(minimum) + " to "
			+ std::to_string(maximum), ResultCode::InvalidInput);
	number = parsed;
	return Result::Success();
}

std::string formatUnixDate(std::int64_t unixTime)
{
	if (unixTime == 0)
		return "N/A";

	const std::int64_t seconds = unixTime > 1000000000000LL ? unixTime / 1000 : unixTime;
	if (seconds < 0 || seconds > 4102444800LL)
		return "Invalid TS";

	std::tm local{};
	const std::time_t time = static_cast<std::time_t>(seconds);
	if (!Utils::SystemUtils::getLocalTime(time, local))
		return "TM Error";

	char buffer[32]{};
	if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d", &local) == 0)
		return "Format Error";
	return buffer;
}

std::string formatRatio(int numerator, int denominator)
{
	if (denominator > 0)
	{
		std::ostringstream output;
		output << std::fixed << std::setprecision(1)
		       << static_cast<double>(numerator) / static_cast<double>(denominator);
		return output.str();
	}
	return numerator > 0 ? "∞" : "-";
}

std::string formatCount(std::int64_t count)
{
	return std::to_string(std::max<std::int64_t>(0, count));
}

std::string formatTimestamp(const std::chrono::system_clock::time_point &time)
{
	const auto timeValue = std::chrono::system_clock::to_time_t(time);
	const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()) % 1000;
	std::tm local{};
	if (!Utils::SystemUtils::getLocalTime(timeValue, local))
		return "00:00:00.000";

	std::ostringstream output;
	output << std::put_time(&local, "%H:%M:%S")
	       << '.' << std::setfill('0') << std::setw(3) << milliseconds.count();
	return output.str();
}

std::string torrentStateToString(int state, bool paused, bool finished)
{
	if (paused)
		return "Paused";
	// libtorrent also flags a seeding torrent as finished.
	constexpr int seeding = 5;
	if (finished && state != seeding)
		return "Finished";

	// libtorrent's state enum is intentionally mapped at the presenter boundary.
	// Keeping this function primitive-only makes it usable by every frontend.
	switch (state)
	{
	case 1:
		return "Checking files";
	case 2:
		return "Downloading metadata";
	case 3:
		return "Downloading";
	case 4:
		return "Finished";
	case 5:
		return "Seeding";
	case 7:
		return "Checking resume data";
	default:
		return "Unknown";
	}
}
} // namespace Presentation::UiFormatters
