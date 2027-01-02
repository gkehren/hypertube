#include "BandwidthController.hpp"

#include <algorithm>
#include <ctime>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace
{
	constexpr std::size_t maxProfiles = 32;
	constexpr std::size_t maxRules = 64;
	constexpr int secondsPerHour = 60 * 60;
	constexpr int secondsPerDay = 24 * secondsPerHour;
	constexpr int secondsPerWeek = 7 * secondsPerDay;
	// Two weeks and a day: a weekly rule can lose one occurrence to the hour
	// skipped by daylight saving, and must still be found a week later.
	constexpr std::time_t transitionHorizon = static_cast<std::time_t>(15) * secondsPerDay;
	constexpr auto maxOverrideDuration = std::chrono::hours(24 * 365);

	bool isMinuteOfDay(int minute)
	{
		return minute >= 0 && minute < BandwidthRule::minutesPerDay;
	}

	bool isBlank(const std::string &text)
	{
		return text.find_first_not_of(" \t\r\n\f\v") == std::string::npos;
	}

	// Seconds since Monday 00:00 on the local wall clock.
	std::optional<int> localSecondOfWeek(std::time_t time)
	{
		std::tm local{};
#ifdef _WIN32
		if (localtime_s(&local, &time) != 0)
			return std::nullopt;
#else
		if (localtime_r(&time, &local) == nullptr)
			return std::nullopt;
#endif
		const int day = (local.tm_wday + 6) % 7;
		// tm_sec is 60 during a leap second.
		return day * secondsPerDay + local.tm_hour * secondsPerHour + local.tm_min * 60 + std::min(local.tm_sec, 59);
	}

	Result invalid(const std::string &message)
	{
		return Result::Failure(message, ResultCode::InvalidInput);
	}
}

BandwidthController::BandwidthController(Apply apply, Clock clock)
	: apply_(std::move(apply)), clock_(std::move(clock))
{
	if (!clock_)
		clock_ = []
		{ return std::chrono::system_clock::now(); };
}

Result BandwidthController::validate(const BandwidthPlan &plan)
{
	if (plan.profiles.size() > maxProfiles)
		return invalid("There are too many bandwidth profiles. Keep at most " + std::to_string(maxProfiles) + ".");
	if (plan.rules.size() > maxRules)
		return invalid("There are too many schedule rules. Keep at most " + std::to_string(maxRules) + ".");

	std::unordered_set<std::string_view> ids;
	for (std::size_t i = 0; i < plan.profiles.size(); ++i)
	{
		const BandwidthProfile &profile = plan.profiles[i];
		const std::string position = "Bandwidth profile " + std::to_string(i + 1);
		if (isBlank(profile.name))
			return invalid(position + " has no name. Enter a name.");
		if (profile.id.empty())
			return invalid(position + " (\"" + profile.name + "\") has no identifier. Delete it and create it again.");
		if (!ids.insert(profile.id).second)
			return invalid(position + " (\"" + profile.name + "\") has the same identifier as another profile. Delete it and create it again.");
		if (profile.downloadLimit < 0)
			return invalid("The download limit of \"" + profile.name + "\" cannot be negative. Use 0 for unlimited.");
		if (profile.uploadLimit < 0)
			return invalid("The upload limit of \"" + profile.name + "\" cannot be negative. Use 0 for unlimited.");
	}

	for (std::size_t i = 0; i < plan.rules.size(); ++i)
	{
		const BandwidthRule &rule = plan.rules[i];
		const std::string position = "Schedule rule " + std::to_string(i + 1);
		if (rule.days == 0)
			return invalid(position + " has no day selected. Select at least one day.");
		if (rule.days > 0x7f)
			return invalid(position + " has an invalid selection of days. Select the days again.");
		if (!isMinuteOfDay(rule.startMinute))
			return invalid(position + " has an invalid start time. Use a time between 00:00 and 23:59.");
		if (!isMinuteOfDay(rule.endMinute))
			return invalid(position + " has an invalid end time. Use a time between 00:00 and 23:59.");
		if (!ids.contains(rule.profileId))
			return invalid(position + " uses a bandwidth profile that does not exist. Choose another profile.");
	}
	return Result::Success();
}

void BandwidthController::configure(int baselineDownload, int baselineUpload, BandwidthPlan plan)
{
	const TimePoint now = clock_();
	// An override that ended under the old plan must not be extended by the new one.
	advanceTo(now);

	configured_ = true;
	baseline_ = {std::max(baselineDownload, 0), std::max(baselineUpload, 0)};
	if (plan != plan_)
	{
		plan_ = std::move(plan);
		compileRules();
		schedule_.reset();
		refreshSchedule(now);

		if (override_ && !override_->profileId.empty() && !findProfile(override_->profileId))
			override_.reset();
		// Without an upcoming transition the previous deadline still bounds the override.
		if (override_ && override_->untilTransition && schedule_ && schedule_->nextTransition)
			override_->deadline = *schedule_->nextTransition;
	}
	evaluate();
}

Result BandwidthController::overrideFor(const std::string &profileId, std::chrono::minutes duration)
{
	if (const Result check = checkOverrideProfile(profileId); !check)
		return check;
	if (duration <= std::chrono::minutes::zero())
		return invalid("The duration must be at least one minute.");
	if (duration > maxOverrideDuration)
		return invalid("The duration cannot be longer than 365 days.");

	const TimePoint now = clock_();
	advanceTo(now);
	override_ = Override{profileId, now + duration, false};
	evaluate();
	return Result::Success();
}

Result BandwidthController::overrideUntilNextTransition(const std::string &profileId)
{
	if (const Result check = checkOverrideProfile(profileId); !check)
		return check;

	advanceTo(clock_());
	if (!schedule_ || !schedule_->nextTransition)
	{
		// The clock was read, so the previous override may have just ended.
		evaluate();
		return Result::Failure(plan_.scheduleEnabled
								   ? "The schedule has no upcoming change. Choose a duration instead."
								   : "The bandwidth schedule is turned off. Turn it on or choose a duration instead.",
							   ResultCode::Unavailable);
	}
	override_ = Override{profileId, *schedule_->nextTransition, true};
	evaluate();
	return Result::Success();
}

void BandwidthController::clearOverride()
{
	override_.reset();
	tick();
}

bool BandwidthController::hasOverride() const
{
	return override_.has_value();
}

void BandwidthController::tick()
{
	advanceTo(clock_());
	evaluate();
}

EffectiveBandwidth BandwidthController::effective() const
{
	return effective_;
}

BandwidthController::Choice BandwidthController::findProfile(const std::string &id) const
{
	// An empty id means "unlimited", even if a damaged plan contains one.
	if (id.empty())
		return std::nullopt;
	const auto it = std::find_if(plan_.profiles.begin(), plan_.profiles.end(),
								 [&id](const BandwidthProfile &profile)
								 { return profile.id == id; });
	if (it == plan_.profiles.end())
		return std::nullopt;
	return static_cast<std::size_t>(it - plan_.profiles.begin());
}

Result BandwidthController::checkOverrideProfile(const std::string &profileId) const
{
	if (profileId.empty() || findProfile(profileId))
		return Result::Success();
	return Result::Failure("This bandwidth profile no longer exists. Choose another profile.", ResultCode::NotFound);
}

void BandwidthController::compileRules()
{
	activeRules_.clear();
	boundaries_.clear();
	if (!plan_.scheduleEnabled)
		return;

	for (const BandwidthRule &rule : plan_.rules)
	{
		if (!rule.enabled || !isMinuteOfDay(rule.startMinute) || !isMinuteOfDay(rule.endMinute))
			continue;
		const Choice profile = findProfile(rule.profileId);
		if (!profile)
			continue;
		activeRules_.push_back({rule.days, rule.startMinute, rule.endMinute, *profile});
		boundaries_.push_back(rule.startMinute);
		boundaries_.push_back(rule.endMinute);
	}
	std::sort(boundaries_.begin(), boundaries_.end());
	boundaries_.erase(std::unique(boundaries_.begin(), boundaries_.end()), boundaries_.end());
}

BandwidthController::Choice BandwidthController::choiceAt(int secondOfWeek) const
{
	const int day = secondOfWeek / secondsPerDay;
	const int minute = secondOfWeek % secondsPerDay / 60;
	const unsigned today = 1u << day;
	const unsigned yesterday = 1u << ((day + 6) % 7);

	for (const ActiveRule &rule : activeRules_)
	{
		const bool startsToday = (rule.days & today) != 0 && minute >= rule.startMinute;
		bool matches = false;
		if (rule.endMinute > rule.startMinute)
			matches = startsToday && minute < rule.endMinute;
		else
			matches = startsToday || ((rule.days & yesterday) != 0 && minute < rule.endMinute);
		if (matches)
			return rule.profile;
	}
	return std::nullopt;
}

int BandwidthController::secondsToNextBoundary(int secondOfWeek) const
{
	const int secondOfDay = secondOfWeek % secondsPerDay;
	const auto next = std::upper_bound(boundaries_.begin(), boundaries_.end(), secondOfDay / 60);
	if (next != boundaries_.end())
		return *next * 60 - secondOfDay;
	return secondsPerDay + boundaries_.front() * 60 - secondOfDay;
}

// Jumps from one rule boundary to the next on the wall clock. A jump that does
// not land on the expected wall-clock time crossed a daylight-saving change, so
// that stretch is walked minute by minute instead.
std::optional<BandwidthController::TimePoint> BandwidthController::findNextTransition(TimePoint now) const
{
	if (activeRules_.empty())
		return std::nullopt;

	std::time_t time = std::chrono::system_clock::to_time_t(now);
	const std::time_t limit = time + transitionHorizon;
	std::optional<int> local = localSecondOfWeek(time);
	if (!local)
		return std::nullopt;
	const Choice current = choiceAt(*local);

	while (time < limit)
	{
		// The cap keeps two opposite offset changes from hiding inside one jump.
		int step = std::min(secondsToNextBoundary(*local), secondsPerHour);
		std::optional<int> next = localSecondOfWeek(time + step);
		if (next && *next != (*local + step) % secondsPerWeek)
		{
			step = 60 - *local % 60;
			next = localSecondOfWeek(time + step);
		}
		if (!next)
			return std::nullopt;
		time += step;
		local = next;
		if (choiceAt(*local) != current)
			return std::chrono::system_clock::from_time_t(time);
	}
	return std::nullopt;
}

void BandwidthController::refreshSchedule(TimePoint now)
{
	if (activeRules_.empty())
	{
		scheduledChoice_.reset();
		schedule_.reset();
		return;
	}

	const std::time_t time = std::chrono::system_clock::to_time_t(now);
	const std::optional<int> local = localSecondOfWeek(time);
	if (!local)
	{
		scheduledChoice_.reset();
		schedule_.reset();
		return;
	}
	scheduledChoice_ = choiceAt(*local);

	// The offset also changes when the user moves to another time zone.
	const std::int64_t offset = ((*local - static_cast<std::int64_t>(time)) % secondsPerWeek + secondsPerWeek) % secondsPerWeek;
	const bool current = schedule_ && now >= schedule_->computedAt && offset == schedule_->zoneOffset &&
						 (!schedule_->nextTransition || now < *schedule_->nextTransition);
	if (!current)
		schedule_ = Schedule{now, offset, findNextTransition(now)};
}

void BandwidthController::advanceTo(TimePoint now)
{
	refreshSchedule(now);

	// Without this, setting the clock back would prolong the override by as much.
	if (override_ && lastNow_ && now < *lastNow_)
	{
		const auto setBack = *lastNow_ - now;
		if (!override_->untilTransition)
			override_->deadline -= setBack;
		// Small corrections must not bring back a transition that just happened.
		else if (setBack > std::chrono::minutes(1))
		{
			if (schedule_ && schedule_->nextTransition)
				override_->deadline = *schedule_->nextTransition;
			else
				override_.reset();
		}
	}
	lastNow_ = now;

	if (override_ && now >= override_->deadline)
		override_.reset();
}

void BandwidthController::evaluate()
{
	EffectiveBandwidth result;
	Choice profile = scheduledChoice_;
	if (override_)
	{
		result.source = EffectiveBandwidth::Source::Override;
		result.until = override_->deadline;
		profile = findProfile(override_->profileId);
		if (!profile)
			result.profileName = "Unlimited";
	}
	else
	{
		result.source = profile ? EffectiveBandwidth::Source::Schedule : EffectiveBandwidth::Source::Baseline;
		if (schedule_)
			result.until = schedule_->nextTransition;
		if (!profile)
		{
			result.downloadLimit = baseline_.download;
			result.uploadLimit = baseline_.upload;
		}
	}
	if (profile)
	{
		const BandwidthProfile &selected = plan_.profiles[*profile];
		result.downloadLimit = std::max(selected.downloadLimit, 0);
		result.uploadLimit = std::max(selected.uploadLimit, 0);
		result.profileId = selected.id;
		result.profileName = selected.name;
	}
	effective_ = std::move(result);

	const Limits limits{effective_.downloadLimit, effective_.uploadLimit};
	if (!configured_ || applied_ == limits)
		return;
	applied_ = limits;
	if (apply_)
		apply_(limits.download, limits.upload);
}
