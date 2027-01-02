#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace Presentation
{
// The transfer rates of the last minute, drawn as two curves on one scale.
class TrafficHistory
{
public:
	static constexpr std::size_t capacity = 60;

	void add(std::int64_t downloadRate, std::int64_t uploadRate);
	// Highest rate of the last minute, both directions together.
	std::int64_t peak() const;

	// Path commands that fill a box of this size. The newest sample is on the
	// right. Empty when nothing was transferred.
	std::string downloadCurve(float width, float height) const { return curve(download_, width, height); }
	std::string uploadCurve(float width, float height) const { return curve(upload_, width, height); }

private:
	using Samples = std::array<std::int64_t, capacity>;
	std::string curve(const Samples &samples, float width, float height) const;

	Samples download_{};
	Samples upload_{};
	// Position of the oldest sample, which the next one replaces.
	std::size_t next_ = 0;
};
} // namespace Presentation
