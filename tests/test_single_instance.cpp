#include <gtest/gtest.h>

#include "SingleInstance.hpp"

#include <chrono>
#include <filesystem>
#include <future>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{
using Utils::SingleInstance;
using Status = SingleInstance::Status;
using namespace std::chrono_literals;

class SingleInstanceTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		std::random_device random;
		directory = std::filesystem::temp_directory_path() / ("hypertube-instance-"
			+ std::to_string(random()) + "-" + std::to_string(random()));
	}
	void TearDown() override
	{
		std::error_code error;
		std::filesystem::remove_all(directory, error);
	}
	std::filesystem::path directory;
};

TEST_F(SingleInstanceTest, ForwardsItemsToTheRunningInstance)
{
	SingleInstance first(directory);
	ASSERT_EQ(first.acquire({}, 0ms), Status::Primary);
	EXPECT_FALSE(first.takeRequests());

	const std::vector<std::string> items{"magnet:?xt=urn:btih:abc", "/tmp/with space\nand newline.torrent"};
	auto second = std::async(std::launch::async, [&] {
		return SingleInstance(directory).acquire(items, 10s);
	});
	std::optional<std::vector<std::string>> received;
	for (int attempt = 0; attempt < 500 && !received; ++attempt)
	{
		received = first.takeRequests();
		std::this_thread::sleep_for(10ms);
	}
	EXPECT_EQ(second.get(), Status::Forwarded);
	ASSERT_TRUE(received);
	EXPECT_EQ(*received, items);
	EXPECT_FALSE(first.takeRequests());
}

TEST_F(SingleInstanceTest, TakesOverWhenTheRunningInstanceExits)
{
	auto first = std::make_unique<SingleInstance>(directory);
	ASSERT_EQ(first->acquire({}, 0ms), Status::Primary);
	SingleInstance second(directory);
	auto result = std::async(std::launch::async, [&] { return second.acquire({"item"}, 10s); });
	std::this_thread::sleep_for(100ms);
	first.reset();
	EXPECT_EQ(result.get(), Status::Primary);
	// The new owner handles its own items; they must not arrive twice.
	EXPECT_FALSE(second.takeRequests());
}

TEST_F(SingleInstanceTest, NeverSharesTheDirectoryWithABusyInstance)
{
	SingleInstance first(directory);
	ASSERT_EQ(first.acquire({}, 0ms), Status::Primary);
	EXPECT_EQ(SingleInstance(directory).acquire({"late"}, 120ms), Status::Unresponsive);
	// The request is kept until the running instance answers again.
	EXPECT_EQ(first.takeRequests(), std::vector<std::string>{"late"});
}

TEST(OpenArgumentsTest, KeepsMagnetsAndMakesPathsAbsolute)
{
	const auto cwd = std::filesystem::temp_directory_path() / "work";
	std::vector<std::string> rejected;
	const auto items = Utils::parseOpenArguments(
		{"MAGNET:?xt=urn:btih:ABC", "a b.torrent", "", "--unknown", "https://example.test/a.torrent"}, cwd, rejected);
	EXPECT_EQ(items, (std::vector<std::string>{"magnet:?xt=urn:btih:ABC", (cwd / "a b.torrent").string()}));
	EXPECT_EQ(rejected, (std::vector<std::string>{"--unknown", "https://example.test/a.torrent"}));
}

#ifndef _WIN32
TEST(OpenArgumentsTest, DecodesFileUris)
{
	std::vector<std::string> rejected;
	const auto items = Utils::parseOpenArguments(
		{"file:///tmp/%C3%A9t%C3%A9%20x.torrent", "file://localhost/tmp/b.torrent", "file://server/c.torrent",
			"file:///tmp/%zz", "file:///tmp/%2"}, "/work", rejected);
	EXPECT_EQ(items, (std::vector<std::string>{"/tmp/\xC3\xA9t\xC3\xA9 x.torrent", "/tmp/b.torrent"}));
	EXPECT_EQ(rejected.size(), 3u);
}
#endif
} // namespace
