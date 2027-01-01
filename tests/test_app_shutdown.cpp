#include <gtest/gtest.h>
#include "App.hpp"
#include "AppPaths.hpp"
#include "presentation/PreferencesController.hpp"
#include "presentation/UiStateController.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

struct AppShutdownTestFixture {
	AppShutdownTestFixture() {
		Utils::AppPaths::resetPortableCache();
		testDir = std::filesystem::temp_directory_path() / ("hypertube_app_shutdown_test_" + std::to_string(
			std::chrono::steady_clock::now().time_since_epoch().count()));
		std::filesystem::create_directories(testDir);
		const auto marker = testDir / "portable.mode";
		std::ofstream(marker) << "";
		Utils::AppPaths::setOverrideExecutableDirectory(testDir);

		EXPECT_TRUE(Utils::AppPaths::isPortable());
		EXPECT_EQ(Utils::AppPaths::configDirectory(), testDir / "config");
		EXPECT_EQ(Utils::AppPaths::dataDirectory(), testDir / "data");
	}
	~AppShutdownTestFixture() {
		Utils::AppPaths::resetPortableCache();
		std::error_code ec;
		std::filesystem::remove_all(testDir, ec);
	}
	std::filesystem::path testDir;
};

TEST(AppShutdownTest, CleanShutdownIsIdempotent)
{
	AppShutdownTestFixture fixture;
	App app;
	Result res = app.initialize();
	ASSERT_TRUE(res);

	// First shutdown call - performs persistence
	app.shutdown();
	const auto torrentsJson = fixture.testDir / "config" / "torrents.json";
	ASSERT_TRUE(std::filesystem::exists(torrentsJson));
	const auto firstWriteTime = std::filesystem::last_write_time(torrentsJson);

	// Second and third shutdown calls must be harmless and idempotent
	app.shutdown();
	app.shutdown();
	const auto thirdWriteTime = std::filesystem::last_write_time(torrentsJson);
	EXPECT_EQ(firstWriteTime, thirdWriteTime);
}

TEST(AppShutdownTest, ShutdownWithPendingPreferencesAndUiStateSave)
{
	AppShutdownTestFixture fixture;
	App app;
	ASSERT_TRUE(app.initialize());

	Presentation::PreferencesController preferencesController(
		app.torrentManager(), app.searchEngine(), app.settingsConfigManager(),
		[](int) {}, {}, Utils::AppPaths::settingsConfigPath().string());

	Presentation::UiStateSnapshot initialSnapshot{0, {250, 200, false, 0, 0}};
	Presentation::UiStateController uiStateController(
		preferencesController, initialSnapshot,
		[](const Presentation::UiStateSnapshot &) {},
		[](const Result &) {});

	// Modify UI state snapshot and trigger pending save
	Presentation::UiStateSnapshot modifiedSnapshot = initialSnapshot;
	modifiedSnapshot.layout.sidebarWidth = 340;
	modifiedSnapshot.layout.bottomPanelHeight = 220;
	uiStateController.request(modifiedSnapshot);

	EXPECT_TRUE(uiStateController.hasPending());

	// Exercise shutdown flow sequence:
	// Flush pending UI state -> Wait for preferences save -> Shutdown App
	Result flushResult = uiStateController.flush();
	EXPECT_TRUE(flushResult);

	Result prefResult = preferencesController.waitForSave();
	EXPECT_TRUE(prefResult);

	app.shutdown();

	// Verify updated UI layout settings persisted cleanly to settingsConfigManager
	const auto savedPreferences = app.settingsConfigManager().getPreferencesSettings();
	EXPECT_EQ(savedPreferences.ui.sidebarWidth, 340);
	EXPECT_EQ(savedPreferences.ui.bottomPanelHeight, 220);
}

TEST(AppShutdownTest, UnreadableTorrentListIsSetAsideInsteadOfOverwritten)
{
	AppShutdownTestFixture fixture;
	const auto config = fixture.testDir / "config";
	std::filesystem::create_directories(config);
	std::ofstream(config / "torrents.json") << "{ broken primary";
	std::ofstream(config / "torrents.json.bak") << "{ broken backup";
	{
		App app;
		ASSERT_TRUE(app.initialize());
		app.shutdown();
	}

	std::vector<std::string> kept;
	for (const auto &entry : std::filesystem::directory_iterator(config))
	{
		if (entry.path().filename().string().find(".corrupt-") == std::string::npos)
			continue;
		std::ifstream file(entry.path());
		kept.emplace_back(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}
	std::sort(kept.begin(), kept.end());
	EXPECT_EQ(kept, (std::vector<std::string>{"{ broken backup", "{ broken primary"}));
}

TEST(AppShutdownTest, NetworkWaitsForInitialization)
{
	AppShutdownTestFixture fixture;
	App app;
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_FALSE(app.torrentManager().isNetworkActive());
	ASSERT_TRUE(app.initialize());
	for (int attempt = 0; attempt < 500 && !app.torrentManager().isNetworkActive(); ++attempt)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_TRUE(app.torrentManager().isNetworkActive());
}

TEST(AppShutdownTest, InvalidProxyKeepsTheApplicationOfflineUntilFixed)
{
	AppShutdownTestFixture fixture;
	const auto config = fixture.testDir / "config";
	std::filesystem::create_directories(config);
	std::ofstream(config / "settings.json")
		<< R"({"version": 2, "settings": {"proxy": {"enabled": true, "type": "socks5", "host": "", "port": 1080}}})";
	App app;
	ASSERT_TRUE(app.initialize());
	app.searchEngine().setApiUrl("http://127.0.0.1:1/search");
	app.searchEngine().setMaxRetries(1);

	// A torrent added meanwhile stays queued, unlike one paused by the user,
	// so that it starts once the network does.
	ASSERT_TRUE(app.torrentManager().addMagnetTorrent(
		"magnet:?xt=urn:btih:1111222233334444555566667777888899990000", (fixture.testDir / "downloads").string()));
	const auto handle = app.torrentManager().getTorrentSnapshot().front().handle;
	EXPECT_TRUE(handle.flags() & lt::torrent_flags::auto_managed);

	SearchResponse response;
	const Result blocked = app.searchEngine().searchTorrents(SearchQuery("private"), response);
	EXPECT_FALSE(blocked);
	EXPECT_NE(blocked.message.find("proxy is enabled but"), std::string::npos) << blocked.message;
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_FALSE(app.torrentManager().isNetworkActive());

	Presentation::PreferencesController preferences(app.torrentManager(), app.searchEngine(),
		app.settingsConfigManager(), [](int) {}, {}, Utils::AppPaths::settingsConfigPath().string());
	auto fixedSettings = preferences.current();
	fixedSettings.proxyEnabled = false;
	fixedSettings.proxyHost = "127.0.0.1";
	ASSERT_TRUE(preferences.beginSave(fixedSettings, std::nullopt, std::nullopt));
	ASSERT_TRUE(preferences.waitForSave());
	for (int attempt = 0; attempt < 500 && !app.torrentManager().isNetworkActive(); ++attempt)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_TRUE(app.torrentManager().isNetworkActive());
	for (int attempt = 0; attempt < 500 && (handle.flags() & lt::torrent_flags::paused); ++attempt)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_FALSE(handle.flags() & lt::torrent_flags::paused);
	const Result direct = app.searchEngine().searchTorrents(SearchQuery("private"), response);
	EXPECT_EQ(direct.message.find("proxy is enabled but"), std::string::npos);
}

TEST(AppShutdownTest, UnreadableProxySettingsNeverConnectDirectly)
{
	for (const char *proxy : {R"("http://proxy.test")", R"({"enabled": "true", "host": ""})"})
	{
		AppShutdownTestFixture fixture;
		const auto config = fixture.testDir / "config";
		std::filesystem::create_directories(config);
		std::ofstream(config / "settings.json") << R"({"version": 2, "settings": {"proxy": )" << proxy << "}}";
		App app;
		ASSERT_TRUE(app.initialize());
		app.searchEngine().setApiUrl("http://127.0.0.1:1/search");
		app.searchEngine().setMaxRetries(1);
		SearchResponse response;
		const Result blocked = app.searchEngine().searchTorrents(SearchQuery("private"), response);
		EXPECT_NE(blocked.message.find("proxy is enabled but"), std::string::npos) << proxy << blocked.message;
		EXPECT_FALSE(app.torrentManager().isNetworkActive()) << proxy;
	}
}

TEST(AppShutdownTest, InvalidTorznabUrlNeverFallsBackToAnotherService)
{
	AppShutdownTestFixture fixture;
	const auto config = fixture.testDir / "config";
	std::filesystem::create_directories(config);
	std::ofstream(config / "settings.json")
		<< R"({"version": 2, "settings": {"search": {"torznab_enabled": true, "torznab_url": "localhost:9117"}}})";
	App app;
	ASSERT_TRUE(app.initialize());
	app.searchEngine().setApiUrl("http://127.0.0.1:1/search");
	app.searchEngine().setMaxRetries(1);

	SearchResponse response;
	const Result result = app.searchEngine().searchTorrents(SearchQuery("private"), response);
	EXPECT_FALSE(result);
	EXPECT_NE(result.message.find("Torznab is enabled but"), std::string::npos) << result.message;
}

TEST(AppShutdownTest, StartsWithWronglyTypedSettings)
{
	AppShutdownTestFixture fixture;
	const auto config = fixture.testDir / "config";
	std::filesystem::create_directories(config);
	std::ofstream(config / "settings.json")
		<< R"({"version": 2, "settings": {"enable_dht": "yes", "proxy": {"port": "1080"}}, "favorites": [{"name": 42}]})";

	App app;
	Result result = Result::Failure("not started");
	ASSERT_NO_THROW(result = app.initialize());
	EXPECT_TRUE(result);
}

} // namespace
