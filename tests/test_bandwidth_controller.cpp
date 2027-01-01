#include <gtest/gtest.h>
#include "BandwidthController.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
	using namespace std::chrono_literals;
	using TimePoint = std::chrono::system_clock::time_point;
	using Source = EffectiveBandwidth::Source;

	constexpr std::uint8_t monday = 1 << 0;
	constexpr std::uint8_t tuesday = 1 << 1;
	constexpr std::uint8_t sunday = 1 << 6;
	constexpr std::uint8_t everyDay = 0x7f;

	constexpr int at(int hour, int minute = 0)
	{
		return hour * 60 + minute;
	}

	// Local wall-clock time in January 2026, where the 5th is a Monday.
	TimePoint january(int day, int hour, int minute = 0, int second = 0)
	{
		std::tm local{};
		local.tm_year = 2026 - 1900;
		local.tm_mon = 0;
		local.tm_mday = day;
		local.tm_hour = hour;
		local.tm_min = minute;
		local.tm_sec = second;
		local.tm_isdst = -1;
		return std::chrono::system_clock::from_time_t(std::mktime(&local));
	}

	BandwidthPlan makePlan(std::vector<BandwidthRule> rules)
	{
		BandwidthPlan plan;
		plan.scheduleEnabled = true;
		plan.profiles = {{"day", "Day", 100, 10}, {"night", "Night", 900, 90}};
		plan.rules = std::move(rules);
		return plan;
	}
}

class BandwidthControllerTest : public ::testing::Test
{
protected:
	using Applied = std::vector<std::pair<int, int>>;

	void configure(std::vector<BandwidthRule> rules)
	{
		controller.configure(500, 50, makePlan(std::move(rules)));
	}

	void moveTo(TimePoint time)
	{
		now = time;
		controller.tick();
	}

	std::string profileAt(TimePoint time)
	{
		moveTo(time);
		return controller.effective().profileId;
	}

	TimePoint now = january(5, 12);
	Applied applied;
	BandwidthController controller{[this](int download, int upload)
								   { applied.emplace_back(download, upload); },
								   [this]
								   { return now; }};
};

TEST_F(BandwidthControllerTest, UsesTheBaselineWithoutASchedule)
{
	controller.tick();
	EXPECT_TRUE(applied.empty()) << "nothing may be applied before the first configure()";

	BandwidthPlan plan = makePlan({{everyDay, at(0), at(0), "day", true}});
	plan.scheduleEnabled = false;
	controller.configure(500, 50, plan);

	EXPECT_EQ(applied, (Applied{{500, 50}}));
	const EffectiveBandwidth effective = controller.effective();
	EXPECT_EQ(effective.source, Source::Baseline);
	EXPECT_EQ(effective.downloadLimit, 500);
	EXPECT_EQ(effective.uploadLimit, 50);
	EXPECT_TRUE(effective.profileId.empty());
	EXPECT_TRUE(effective.profileName.empty());
	EXPECT_FALSE(effective.until.has_value());
}

TEST_F(BandwidthControllerTest, AppliesAnUnlimitedBaselineOnce)
{
	controller.configure(0, 0, {});
	controller.configure(0, 0, {});
	EXPECT_EQ(applied, (Applied{{0, 0}}));
}

TEST_F(BandwidthControllerTest, MatchesRulesByDayAndTime)
{
	configure({{monday, at(9), at(17), "day", true}});

	EXPECT_EQ(profileAt(january(5, 8, 59, 59)), "");
	EXPECT_EQ(controller.effective().source, Source::Baseline);
	EXPECT_EQ(controller.effective().until, january(5, 9));

	EXPECT_EQ(profileAt(january(5, 9)), "day");
	EXPECT_EQ(controller.effective().source, Source::Schedule);
	EXPECT_EQ(controller.effective().profileName, "Day");
	EXPECT_EQ(controller.effective().downloadLimit, 100);
	EXPECT_EQ(controller.effective().uploadLimit, 10);
	EXPECT_EQ(controller.effective().until, january(5, 17));

	EXPECT_EQ(profileAt(january(5, 16, 59, 59)), "day");
	EXPECT_EQ(profileAt(january(5, 17)), "");
	EXPECT_EQ(controller.effective().until, january(12, 9));
	EXPECT_EQ(profileAt(january(6, 12)), "");
	EXPECT_EQ(profileAt(january(12, 12)), "day");
}

TEST_F(BandwidthControllerTest, WrapsPastMidnightFromTheStartingDay)
{
	configure({{monday, at(22), at(6), "night", true}});

	EXPECT_EQ(profileAt(january(5, 3)), "") << "Sunday night is not selected";
	EXPECT_EQ(profileAt(january(5, 22)), "night");
	EXPECT_EQ(controller.effective().until, january(6, 6));
	EXPECT_EQ(profileAt(january(6, 5, 59)), "night");
	EXPECT_EQ(profileAt(january(6, 6)), "");
	EXPECT_EQ(profileAt(january(6, 22)), "");
}

TEST_F(BandwidthControllerTest, WrapsFromSundayToMonday)
{
	configure({{sunday, at(22), at(6), "night", true}});

	EXPECT_EQ(profileAt(january(11, 3)), "");
	EXPECT_EQ(profileAt(january(11, 23)), "night");
	EXPECT_EQ(controller.effective().until, january(12, 6));
	EXPECT_EQ(profileAt(january(12, 0)), "night");
	EXPECT_EQ(profileAt(january(12, 6)), "");
}

TEST_F(BandwidthControllerTest, EqualStartAndEndCoverTwentyFourHours)
{
	configure({{tuesday, at(8), at(8), "day", true}});

	EXPECT_EQ(profileAt(january(6, 7, 59)), "");
	EXPECT_EQ(profileAt(january(6, 8)), "day");
	EXPECT_EQ(profileAt(january(7, 7, 59)), "day");
	EXPECT_EQ(profileAt(january(7, 8)), "");
}

TEST_F(BandwidthControllerTest, FirstMatchingRuleWins)
{
	configure({{everyDay, at(12), at(14), "night", true}, {everyDay, at(9), at(17), "day", true}});

	EXPECT_EQ(profileAt(january(5, 11)), "day");
	EXPECT_EQ(profileAt(january(5, 13)), "night");
	EXPECT_EQ(profileAt(january(5, 15)), "day");
}

TEST_F(BandwidthControllerTest, IgnoresDisabledAndBrokenRules)
{
	configure({{everyDay, at(0), at(0), "night", false},
			   {everyDay, at(0), at(0), "missing", true},
			   {everyDay, -5, at(0), "night", true},
			   {everyDay, at(0), 99999, "night", true},
			   {everyDay, at(9), at(17), "day", true}});

	EXPECT_EQ(profileAt(january(5, 12)), "day");
	EXPECT_EQ(profileAt(january(5, 18)), "");
}

TEST_F(BandwidthControllerTest, AppliesOnlyWhenTheLimitsChange)
{
	configure({{everyDay, at(9), at(17), "day", true}});
	for (int i = 0; i < 20; ++i)
		moveTo(now + 250ms);
	EXPECT_EQ(applied, (Applied{{100, 10}}));

	moveTo(january(5, 17));
	moveTo(january(5, 18));
	EXPECT_EQ(applied, (Applied{{100, 10}, {500, 50}}));

	// The source changes but the limits do not.
	BandwidthPlan plan = makePlan({{everyDay, at(0), at(0), "same", true}});
	plan.profiles.push_back({"same", "Same as baseline", 500, 50});
	controller.configure(500, 50, plan);
	EXPECT_EQ(controller.effective().source, Source::Schedule);
	EXPECT_EQ(applied.size(), 2u);

	plan.scheduleEnabled = false;
	controller.configure(600, 50, plan);
	EXPECT_EQ(applied.back(), (std::pair<int, int>{600, 50}));
}

TEST_F(BandwidthControllerTest, AdjacentRulesWithTheSameProfileAreNotATransition)
{
	configure({{everyDay, at(9), at(13), "day", true}, {everyDay, at(13), at(17), "day", true}});
	EXPECT_EQ(controller.effective().until, january(5, 17));
}

TEST_F(BandwidthControllerTest, OverrideExpiresAfterItsDuration)
{
	configure({{everyDay, at(9), at(17), "day", true}});
	ASSERT_TRUE(controller.overrideFor("night", 30min));

	EXPECT_TRUE(controller.hasOverride());
	EXPECT_EQ(controller.effective().source, Source::Override);
	EXPECT_EQ(controller.effective().profileName, "Night");
	EXPECT_EQ(controller.effective().until, january(5, 12, 30));
	EXPECT_EQ(applied.back(), (std::pair<int, int>{900, 90}));

	moveTo(january(5, 12, 29, 59));
	EXPECT_TRUE(controller.hasOverride());
	moveTo(january(5, 12, 30));
	EXPECT_FALSE(controller.hasOverride());
	EXPECT_EQ(controller.effective().source, Source::Schedule);
	EXPECT_EQ(applied.back(), (std::pair<int, int>{100, 10}));
}

TEST_F(BandwidthControllerTest, UnlimitedOverrideCanBeCleared)
{
	configure({});
	ASSERT_TRUE(controller.overrideFor("", 60min));
	EXPECT_EQ(controller.effective().profileName, "Unlimited");
	EXPECT_TRUE(controller.effective().profileId.empty());
	EXPECT_EQ(applied.back(), (std::pair<int, int>{0, 0}));

	controller.clearOverride();
	EXPECT_FALSE(controller.hasOverride());
	EXPECT_EQ(controller.effective().source, Source::Baseline);
	EXPECT_EQ(applied.back(), (std::pair<int, int>{500, 50}));
}

TEST_F(BandwidthControllerTest, RejectedOverrideKeepsTheCurrentOne)
{
	configure({});
	ASSERT_TRUE(controller.overrideFor("night", 60min));

	const Result unknown = controller.overrideFor("missing", 60min);
	EXPECT_FALSE(unknown);
	EXPECT_EQ(unknown.code, ResultCode::NotFound);
	EXPECT_FALSE(controller.overrideFor("day", 0min));
	EXPECT_FALSE(controller.overrideFor("day", -1min));
	EXPECT_FALSE(controller.overrideFor("day", (std::chrono::minutes::max)()));
	EXPECT_FALSE(controller.overrideUntilNextTransition("missing"));
	EXPECT_FALSE(controller.overrideUntilNextTransition("day"));

	EXPECT_EQ(controller.effective().profileId, "night");
}

TEST_F(BandwidthControllerTest, OverrideUntilTheNextTransition)
{
	configure({{everyDay, at(9), at(17), "day", true}});
	ASSERT_TRUE(controller.overrideUntilNextTransition("night"));
	EXPECT_EQ(controller.effective().until, january(5, 17));

	moveTo(january(5, 16, 59, 59));
	EXPECT_EQ(controller.effective().source, Source::Override);
	moveTo(january(5, 17));
	EXPECT_FALSE(controller.hasOverride());
	EXPECT_EQ(controller.effective().source, Source::Baseline);

	ASSERT_TRUE(controller.overrideUntilNextTransition(""));
	EXPECT_EQ(controller.effective().until, january(6, 9));
}

TEST_F(BandwidthControllerTest, OverrideUntilTransitionFollowsAnEditedSchedule)
{
	configure({{everyDay, at(9), at(17), "day", true}});
	ASSERT_TRUE(controller.overrideUntilNextTransition("night"));

	configure({{everyDay, at(9), at(15), "day", true}});
	EXPECT_EQ(controller.effective().until, january(5, 15));

	// Nothing to wait for any more: the known deadline still ends the override.
	controller.configure(500, 50, [] {
		BandwidthPlan plan = makePlan({});
		plan.scheduleEnabled = false;
		return plan;
	}());
	EXPECT_EQ(controller.effective().until, january(5, 15));
	moveTo(january(5, 15));
	EXPECT_FALSE(controller.hasOverride());
}

TEST_F(BandwidthControllerTest, OverrideUntilTransitionNeedsATransition)
{
	BandwidthPlan plan = makePlan({{everyDay, at(9), at(17), "day", true}});
	plan.scheduleEnabled = false;
	controller.configure(500, 50, plan);
	const Result disabled = controller.overrideUntilNextTransition("night");
	EXPECT_FALSE(disabled);
	EXPECT_NE(disabled.message.find("turned off"), std::string::npos);

	configure({{everyDay, at(0), at(0), "day", true}});
	const Result constant = controller.overrideUntilNextTransition("night");
	EXPECT_FALSE(constant);
	EXPECT_NE(constant.message.find("Choose a duration"), std::string::npos);
	EXPECT_FALSE(controller.effective().until.has_value());
	EXPECT_FALSE(controller.hasOverride());
}

TEST_F(BandwidthControllerTest, OverrideFollowsItsEditedProfile)
{
	configure({});
	ASSERT_TRUE(controller.overrideFor("night", 60min));

	BandwidthPlan plan = makePlan({});
	plan.profiles[1].name = "Evening";
	plan.profiles[1].downloadLimit = 700;
	controller.configure(500, 50, plan);

	EXPECT_TRUE(controller.hasOverride());
	EXPECT_EQ(controller.effective().profileName, "Evening");
	EXPECT_EQ(controller.effective().until, january(5, 13));
	EXPECT_EQ(applied.back(), (std::pair<int, int>{700, 90}));
}

TEST_F(BandwidthControllerTest, OverrideIsDroppedWithItsProfile)
{
	configure({});
	ASSERT_TRUE(controller.overrideFor("night", 60min));

	BandwidthPlan plan = makePlan({});
	plan.profiles.pop_back();
	controller.configure(500, 50, plan);
	EXPECT_FALSE(controller.hasOverride());
	EXPECT_EQ(applied.back(), (std::pair<int, int>{500, 50}));

	// An unlimited override does not depend on any profile.
	ASSERT_TRUE(controller.overrideFor("", 60min));
	controller.configure(500, 50, {});
	EXPECT_TRUE(controller.hasOverride());
}

TEST_F(BandwidthControllerTest, SurvivesAClockSetBack)
{
	configure({{everyDay, at(9), at(17), "day", true}});
	ASSERT_TRUE(controller.overrideFor("night", 60min));
	moveTo(january(5, 12, 20));

	// A day earlier, the 40 remaining minutes are still 40 minutes.
	moveTo(january(4, 12, 20));
	EXPECT_EQ(controller.effective().until, january(4, 13));
	moveTo(january(4, 13));
	EXPECT_FALSE(controller.hasOverride());
	EXPECT_EQ(controller.effective().until, january(4, 17));

	ASSERT_TRUE(controller.overrideUntilNextTransition("night"));
	moveTo(january(2, 10));
	EXPECT_EQ(controller.effective().until, january(2, 17));
	moveTo(january(2, 17));
	EXPECT_FALSE(controller.hasOverride());
}

TEST_F(BandwidthControllerTest, SmallClockCorrectionKeepsTheOverride)
{
	configure({{everyDay, at(9), at(17), "day", true}});
	moveTo(january(5, 17));
	ASSERT_TRUE(controller.overrideUntilNextTransition("night"));
	moveTo(january(5, 16, 59, 58));
	moveTo(january(5, 17, 0, 1));
	EXPECT_TRUE(controller.hasOverride());
	EXPECT_EQ(controller.effective().until, january(6, 9));
}

TEST(BandwidthPlanValidationTest, AcceptsValidPlans)
{
	EXPECT_TRUE(BandwidthController::validate({}));
	EXPECT_TRUE(BandwidthController::validate(makePlan({{everyDay, 0, 1439, "day", true}, {monday, 0, 0, "night", false}})));

	BandwidthPlan full;
	for (int i = 0; i < 32; ++i)
		full.profiles.push_back({std::to_string(i), "Profile", 0, 0});
	full.rules.assign(64, {monday, 0, 60, "0", true});
	EXPECT_TRUE(BandwidthController::validate(full));
}

TEST(BandwidthPlanValidationTest, ExplainsWhatIsWrong)
{
	const auto expectFailure = [](const std::string &expected, const auto &breakPlan)
	{
		BandwidthPlan plan = makePlan({{monday, at(9), at(17), "day", true}});
		breakPlan(plan);
		const Result result = BandwidthController::validate(plan);
		EXPECT_FALSE(result) << expected;
		EXPECT_EQ(result.code, ResultCode::InvalidInput);
		EXPECT_NE(result.message.find(expected), std::string::npos) << result.message;
	};

	expectFailure("no identifier", [](BandwidthPlan &plan) { plan.profiles[1].id.clear(); });
	expectFailure("same identifier", [](BandwidthPlan &plan) { plan.profiles[1].id = "day"; });
	expectFailure("profile 2 has no name", [](BandwidthPlan &plan) { plan.profiles[1].name = " \t "; });
	expectFailure("download limit of \"Day\"", [](BandwidthPlan &plan) { plan.profiles[0].downloadLimit = -1; });
	expectFailure("upload limit of \"Night\"", [](BandwidthPlan &plan) { plan.profiles[1].uploadLimit = -1; });
	expectFailure("no day selected", [](BandwidthPlan &plan) { plan.rules[0].days = 0; });
	expectFailure("invalid selection of days", [](BandwidthPlan &plan) { plan.rules[0].days = 0x80; });
	expectFailure("invalid start time", [](BandwidthPlan &plan) { plan.rules[0].startMinute = -1; });
	expectFailure("invalid start time", [](BandwidthPlan &plan) { plan.rules[0].startMinute = 1440; });
	expectFailure("invalid end time", [](BandwidthPlan &plan) { plan.rules[0].endMinute = 1440; });
	expectFailure("rule 1 uses a bandwidth profile that does not exist", [](BandwidthPlan &plan) { plan.rules[0].profileId = "gone"; });
	expectFailure("at most 32", [](BandwidthPlan &plan) { plan.profiles.resize(33); });
	expectFailure("at most 64", [](BandwidthPlan &plan) { plan.rules.resize(65); });
}

#ifndef _WIN32
// Europe/Paris in 2026: 02:00 becomes 03:00 on Sunday 29 March, and 03:00
// becomes 02:00 on Sunday 25 October. Both happen at 01:00 UTC.
class BandwidthControllerDstTest : public BandwidthControllerTest
{
protected:
	void SetUp() override
	{
		if (const char *current = std::getenv("TZ"))
			previousZone = current;
		setenv("TZ", "Europe/Paris", 1);
		tzset();

		const std::time_t summer = std::chrono::system_clock::to_time_t(utc(7, 1, 0));
		std::tm local{};
		localtime_r(&summer, &local);
		if (local.tm_hour != 2)
			GTEST_SKIP() << "The Europe/Paris time zone is not installed";
	}

	void TearDown() override
	{
		if (previousZone)
			setenv("TZ", previousZone->c_str(), 1);
		else
			unsetenv("TZ");
		tzset();
	}

	static TimePoint utc(unsigned month, unsigned day, int hour, int minute = 0)
	{
		const std::chrono::sys_days date = std::chrono::year(2026) / std::chrono::month(month) / std::chrono::day(day);
		return date + std::chrono::hours(hour) + std::chrono::minutes(minute);
	}

	std::optional<std::string> previousZone;
};

TEST_F(BandwidthControllerDstTest, RuleInsideTheSkippedHourDoesNotRunThatDay)
{
	now = utc(3, 28, 12);
	configure({{sunday, at(2), at(3), "night", true}});
	// 5 April, 02:00 CEST. The occurrence of 29 March does not exist.
	EXPECT_EQ(controller.effective().until, utc(4, 5, 0));

	EXPECT_EQ(profileAt(utc(3, 29, 0, 59)), "");
	EXPECT_EQ(profileAt(utc(3, 29, 1)), "");
	EXPECT_EQ(profileAt(utc(4, 5, 0)), "night");

	// Just after an occurrence, the next one is two weeks away.
	now = utc(3, 22, 2);
	controller.tick();
	EXPECT_EQ(controller.effective().until, utc(4, 5, 0));
}

TEST_F(BandwidthControllerDstTest, RuleAcrossTheSkippedHourFollowsTheWallClock)
{
	now = utc(3, 28, 23);
	configure({{sunday, at(2, 30), at(5), "night", true}});
	// 02:30 is skipped, so the rule starts when the clock jumps to 03:00.
	EXPECT_EQ(controller.effective().until, utc(3, 29, 1));
	EXPECT_EQ(profileAt(utc(3, 29, 0, 59)), "");
	EXPECT_EQ(profileAt(utc(3, 29, 1)), "night");
	EXPECT_EQ(controller.effective().until, utc(3, 29, 3));
	EXPECT_EQ(profileAt(utc(3, 29, 3)), "");
}

TEST_F(BandwidthControllerDstTest, RuleInsideTheRepeatedHourRunsTwice)
{
	now = utc(10, 24, 22);
	configure({{sunday, at(2), at(2, 30), "night", true}});
	EXPECT_EQ(controller.effective().until, utc(10, 25, 0));

	EXPECT_EQ(profileAt(utc(10, 25, 0)), "night");
	EXPECT_EQ(controller.effective().until, utc(10, 25, 0, 30));
	EXPECT_EQ(profileAt(utc(10, 25, 0, 30)), "");
	EXPECT_EQ(controller.effective().until, utc(10, 25, 1));
	EXPECT_EQ(profileAt(utc(10, 25, 1)), "night");
	EXPECT_EQ(profileAt(utc(10, 25, 1, 30)), "");
	EXPECT_EQ(controller.effective().until, utc(11, 1, 1));
}

TEST_F(BandwidthControllerDstTest, OverrideDurationIsRealTime)
{
	now = utc(3, 29, 0, 30);
	configure({});
	ASSERT_TRUE(controller.overrideFor("night", 60min));
	EXPECT_EQ(profileAt(utc(3, 29, 1, 29)), "night");
	EXPECT_EQ(profileAt(utc(3, 29, 1, 30)), "");

	moveTo(utc(10, 25, 0, 30));
	ASSERT_TRUE(controller.overrideFor("night", 60min));
	EXPECT_EQ(profileAt(utc(10, 25, 1, 29)), "night");
	EXPECT_EQ(profileAt(utc(10, 25, 1, 30)), "");
}

// Compares the boundary-jumping search with what ticking every minute observes.
TEST_F(BandwidthControllerDstTest, AnnouncedTransitionsMatchTheObservedOnes)
{
	for (const TimePoint start : {utc(3, 27, 0), utc(10, 23, 0)})
	{
		now = start;
		configure({{everyDay, at(1, 45), at(2, 15), "day", true},
				   {sunday, at(2, 40), at(3, 10), "night", true},
				   {everyDay, at(23), at(2, 50), "night", true}});
		auto announced = controller.effective().until;
		std::string previous = controller.effective().profileId;
		int transitions = 0;
		for (now = start + 1min; now < start + std::chrono::hours(24 * 4); now += 1min)
		{
			controller.tick();
			const EffectiveBandwidth effective = controller.effective();
			if (effective.profileId != previous)
			{
				ASSERT_EQ(announced, now);
				++transitions;
			}
			else
				ASSERT_EQ(announced, effective.until);
			announced = effective.until;
			previous = effective.profileId;
		}
		EXPECT_GT(transitions, 8);
	}
}
#endif
