#include "presentation/TrafficHistory.hpp"

#include <algorithm>
#include <cstdio>

namespace Presentation
{
void TrafficHistory::add(std::int64_t downloadRate, std::int64_t uploadRate)
{
	download_[next_] = std::max<std::int64_t>(0, downloadRate);
	upload_[next_] = std::max<std::int64_t>(0, uploadRate);
	next_ = (next_ + 1) % capacity;
}

std::int64_t TrafficHistory::peak() const
{
	return std::max(*std::max_element(download_.begin(), download_.end()),
		*std::max_element(upload_.begin(), upload_.end()));
}

std::string TrafficHistory::curve(const Samples &samples, float width, float height) const
{
	// Keeps the noise of an idle connection at the bottom.
	constexpr std::int64_t smallestScale = 16 * 1024;
	if (width <= 0.0f || height <= 0.0f || std::all_of(samples.begin(), samples.end(), [](std::int64_t rate) { return rate == 0; }))
		return {};
	const auto scale = static_cast<double>(std::max(peak(), smallestScale));
	// Room for the stroke at the top and at the bottom.
	constexpr double margin = 1.0;
	const double usable = std::max(0.0, static_cast<double>(height) - 2.0 * margin);

	std::string commands;
	commands.reserve(capacity * 14);
	for (std::size_t index = 0; index < capacity; ++index)
	{
		const double x = static_cast<double>(width) * static_cast<double>(index) / static_cast<double>(capacity - 1);
		const double y = margin + usable * (1.0 - static_cast<double>(samples[(next_ + index) % capacity]) / scale);
		// Tenths of a pixel, written as integers: the decimal separator of
		// printf depends on the locale.
		const int tenthsX = static_cast<int>(x * 10.0 + 0.5);
		const int tenthsY = static_cast<int>(y * 10.0 + 0.5);
		char point[48]{};
		std::snprintf(point, sizeof(point), "%c%d.%d %d.%d", index == 0 ? 'M' : 'L',
			tenthsX / 10, tenthsX % 10, tenthsY / 10, tenthsY % 10);
		commands += point;
	}
	return commands;
}
} // namespace Presentation
