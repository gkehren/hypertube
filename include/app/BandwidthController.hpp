#pragma once

#include "AutomationSettings.hpp"
#include "Result.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct EffectiveBandwidth
{
	enum class Source
	{
		Baseline,
		Schedule,
		Override
	};

	// Bytes per second, 0 means unlimited.
	int downloadLimit = 0;
	int uploadLimit = 0;
	// Empty for the baseline and for an unlimited override.
	std::string profileId;
	// "Unlimited" for an unlimited override, empty for the baseline.
	std::string profileName;
	Source source = Source::Baseline;
	// When the current choice ends, if known.
	std::optional<std::chrono::system_clock::time_point> until;
};

// Picks the global transfer limits: a temporary override first, then the first
// matching rule of the weekly schedule, then the baseline.
//
// Threading: not synchronized. Every member must be called from one thread (the
// UI thread), which is also the thread that runs the Apply callback.
//
// Time: rules follow the local wall clock. When daylight saving starts, the
// skipped hour does not occur, so a rule inside it does not run that day. When
// it ends, the repeated hour matches twice. Durations passed to overrideFor()
// are real elapsed time and are not affected by either change.
class BandwidthController
{
public:
	using Clock = std::function<std::chrono::system_clock::time_point()>;
	using Apply = std::function<void(int downloadLimit, int uploadLimit)>;

	explicit BandwidthController(Apply apply, Clock clock = {});

	// Failure messages are meant to be shown to the user.
	static Result validate(const BandwidthPlan &plan);

	// Evaluates immediately. Nothing is applied before the first call. An active
	// override is kept with the new values of its profile, or dropped if that
	// profile no longer exists. Invalid rules are ignored, so a damaged plan
	// cannot break the evaluation.
	void configure(int baselineDownload, int baselineUpload, BandwidthPlan plan);

	// An empty profileId means unlimited. On failure the current override, if
	// any, is left as it was.
	Result overrideFor(const std::string &profileId, std::chrono::minutes duration);
	Result overrideUntilNextTransition(const std::string &profileId);
	void clearOverride();
	bool hasOverride() const;

	// Re-evaluates and calls Apply only when the limits change. Cheap enough to
	// be called several times a second.
	void tick();

	// The choice made by the last evaluation. Does not read the clock.
	EffectiveBandwidth effective() const;

private:
	using TimePoint = std::chrono::system_clock::time_point;

	// Index into plan_.profiles, empty for the baseline.
	using Choice = std::optional<std::size_t>;

	struct ActiveRule
	{
		std::uint8_t days;
		int startMinute;
		int endMinute;
		std::size_t profile;
	};

	struct Override
	{
		std::string profileId;
		TimePoint deadline;
		bool untilTransition = false;
	};

	struct Schedule
	{
		TimePoint computedAt;
		// Local time minus UTC, modulo one week.
		std::int64_t zoneOffset = 0;
		std::optional<TimePoint> nextTransition;
	};

	struct Limits
	{
		int download = 0;
		int upload = 0;

		bool operator==(const Limits &) const = default;
	};

	Choice findProfile(const std::string &id) const;
	Choice choiceAt(int secondOfWeek) const;
	std::optional<TimePoint> findNextTransition(TimePoint now) const;
	int secondsToNextBoundary(int secondOfWeek) const;
	void compileRules();
	void refreshSchedule(TimePoint now);
	// Brings the cached schedule and the override up to date with the clock.
	void advanceTo(TimePoint now);
	void evaluate();
	Result checkOverrideProfile(const std::string &profileId) const;

	Apply apply_;
	Clock clock_;
	bool configured_ = false;
	Limits baseline_;
	BandwidthPlan plan_;
	std::vector<ActiveRule> activeRules_;
	// Sorted minutes of the day at which a rule starts or ends.
	std::vector<int> boundaries_;
	Choice scheduledChoice_;
	std::optional<Schedule> schedule_;
	std::optional<Override> override_;
	std::optional<TimePoint> lastNow_;
	std::optional<Limits> applied_;
	EffectiveBandwidth effective_;
};
