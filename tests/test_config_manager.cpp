#include <gtest/gtest.h>
#include <fstream>
#include <filesystem>
#include <random>
#include <thread>
#include <atomic>
#include <iterator>
#ifndef _WIN32
#include <unistd.h>
#endif
#include "../include/app/ConfigManager.hpp"
#include "AppPaths.hpp"
#include "SearchEngine.hpp"

namespace fs = std::filesystem;

class ConfigManagerTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		// Create a unique temporary directory for test configs
		fs::path tempBase = fs::temp_directory_path();
		std::random_device rd;
		std::mt19937 gen(rd());
		std::uniform_int_distribution<> dis(1000, 9999);
		testDir = tempBase / ("hypertube_config_test_" + std::to_string(dis(gen)));
		fs::create_directories(testDir);
	}

	void TearDown() override
	{
		// Clean up test directory
		if (fs::exists(testDir))
		{
			fs::remove_all(testDir);
		}
	}

	fs::path testDir;
};

TEST_F(ConfigManagerTest, CreateDefaultConfig)
{
	ConfigManager manager;
	std::string configPath = (testDir / "settings.json").string();

	// Load config (should create default since file doesn't exist)
	manager.load(configPath);

	// Check version
	EXPECT_EQ(manager.getConfigVersion(), 3);

	// Check default values
	EXPECT_EQ(manager.getDownloadSpeedLimit(), 0);
	EXPECT_EQ(manager.getUploadSpeedLimit(), 0);
	EXPECT_EQ(manager.getDownloadPath(), "~/Downloads");
	EXPECT_TRUE(manager.getEnableDHT());
	EXPECT_TRUE(manager.getEnableUPnP());
	EXPECT_TRUE(manager.getEnableNATPMP());
}

TEST_F(ConfigManagerTest, SaveAndLoadConfig)
{
	ConfigManager manager;
	std::string configPath = (testDir / "settings.json").string();

	// Set some values
	manager.setDownloadSpeedLimit(1024000);
	manager.setUploadSpeedLimit(512000);
	manager.setDownloadPath("/custom/downloads");
	manager.setEnableDHT(false);
	manager.setEnableUPnP(false);
	manager.setEnableNATPMP(true);

	// Save config
	manager.save(configPath);
	manager.waitForAsyncOperations();

	// Load into a new manager
	ConfigManager manager2;
	manager2.load(configPath);

	// Verify values
	EXPECT_EQ(manager2.getDownloadSpeedLimit(), 1024000);
	EXPECT_EQ(manager2.getUploadSpeedLimit(), 512000);
	EXPECT_EQ(manager2.getDownloadPath(), "/custom/downloads");
	EXPECT_FALSE(manager2.getEnableDHT());
	EXPECT_FALSE(manager2.getEnableUPnP());
	EXPECT_TRUE(manager2.getEnableNATPMP());
}

TEST_F(ConfigManagerTest, PersistsExtendedThemeRangeAndLegacyNames)
{
	const std::string configPath = (testDir / "themes.json").string();
	ConfigManager manager;
	manager.setTheme(7);
	manager.save(configPath);
	manager.waitForAsyncOperations();

	ConfigManager restored;
	ASSERT_TRUE(restored.load(configPath));
	EXPECT_EQ(restored.getTheme(), 7);
	EXPECT_EQ(restored.getPreferencesSettings().theme, 7);

	restored.setTheme(999);
	EXPECT_EQ(restored.getTheme(), 7);
	{
		std::ofstream file(configPath);
		file << R"({"version":2,"theme":"high-contrast","settings":{}})";
	}
	ConfigManager legacy;
	ASSERT_TRUE(legacy.load(configPath));
	EXPECT_EQ(legacy.getTheme(), 7);
}

TEST_F(ConfigManagerTest, PersistsUiLayoutAndMigratesMissingDefaults)
{
	const std::string configPath = (testDir / "ui-layout.json").string();
	{
		std::ofstream file(configPath);
		file << R"({"version":1,"settings":{}})";
	}

	ConfigManager manager;
	ASSERT_TRUE(manager.load(configPath));
	EXPECT_EQ(manager.getConfigVersion(), 3);
	const PreferencesSettings defaults = manager.getPreferencesSettings();
	EXPECT_EQ(defaults.ui.sidebarWidth, 240);
	EXPECT_EQ(defaults.ui.bottomPanelHeight, 300);

	PreferencesSettings candidate = defaults;
	candidate.ui.sidebarWidth = 360;
	candidate.ui.bottomPanelHeight = 420;
	candidate.ui.sidebarCollapsed = true;
	candidate.ui.selectedMainTab = 2;
	candidate.ui.selectedDetailsTab = 1;
	ASSERT_TRUE(manager.savePreferencesCandidate(configPath, candidate).get());
	ASSERT_TRUE(manager.commitPreferences(candidate));

	ConfigManager restored;
	ASSERT_TRUE(restored.load(configPath));
	const PreferencesSettings saved = restored.getPreferencesSettings();
	EXPECT_EQ(saved.ui.sidebarWidth, 360);
	EXPECT_EQ(saved.ui.bottomPanelHeight, 420);
	EXPECT_TRUE(saved.ui.sidebarCollapsed);
	EXPECT_EQ(saved.ui.selectedMainTab, 2);
	EXPECT_EQ(saved.ui.selectedDetailsTab, 1);
}

TEST_F(ConfigManagerTest, PreferencesCandidateCommitsOnlyAfterDurableSave)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "transactional-settings.json").string();
	manager.load(configPath);
	PreferencesSettings candidate = manager.getPreferencesSettings();
	candidate.downloadSpeedLimit = 123456;
	candidate.downloadPath = "/transactional/path";
	candidate.enableDht = false;

	SaveHandle save = manager.savePreferencesCandidate(configPath, candidate);
	ASSERT_EQ(save.get().code, ResultCode::None);
	EXPECT_EQ(manager.getDownloadSpeedLimit(), 0);
	EXPECT_NE(manager.getDownloadPath(), "/transactional/path");
	ASSERT_TRUE(manager.commitPreferences(candidate));
	EXPECT_EQ(manager.getDownloadSpeedLimit(), 123456);
	EXPECT_EQ(manager.getDownloadPath(), "/transactional/path");

	ConfigManager restored;
	ASSERT_TRUE(restored.load(configPath));
	EXPECT_EQ(restored.getDownloadSpeedLimit(), 123456);
	EXPECT_FALSE(restored.getEnableDHT());
}

TEST_F(ConfigManagerTest, FinalSettingsSnapshotKeepsCommittedPreferences)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "final-settings-snapshot.json").string();
	ASSERT_TRUE(manager.load(configPath));

	PreferencesSettings candidate = manager.getPreferencesSettings();
	candidate.downloadSpeedLimit = 456789;
	candidate.ui.sidebarWidth = 360;
	ASSERT_TRUE(manager.savePreferencesCandidate(configPath, candidate).get());
	ASSERT_TRUE(manager.commitPreferences(candidate));

	manager.save(configPath);
	manager.waitForAsyncOperations();

	ConfigManager restored;
	ASSERT_TRUE(restored.load(configPath));
	EXPECT_EQ(restored.getDownloadSpeedLimit(), 456789);
	EXPECT_EQ(restored.getPreferencesSettings().ui.sidebarWidth, 360);
}

TEST_F(ConfigManagerTest, PreferencesCandidatePreservesUnknownData)
{
	const std::string configPath = (testDir / "transactional-unknown.json").string();
	{
		std::ofstream file(configPath);
		file << R"({"version":1,"custom":42,"settings":{"custom_setting":"keep"}})";
	}
	ConfigManager manager;
	ASSERT_TRUE(manager.load(configPath));
	PreferencesSettings candidate = manager.getPreferencesSettings();
	candidate.proxyPort = 9999;
	ASSERT_TRUE(manager.savePreferencesCandidate(configPath, candidate).get());
	ConfigManager restored;
	ASSERT_TRUE(restored.load(configPath));
	EXPECT_EQ(restored.getConfig()["custom"], 42);
	EXPECT_EQ(restored.getConfig()["settings"]["custom_setting"], "keep");
	EXPECT_EQ(restored.getProxyPort(), 9999);
}

TEST_F(ConfigManagerTest, PersistsSearchAndProxySettingsWithoutSecrets)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "network-settings.json").string();
	manager.setTorznabEnabled(true);
	manager.setTorznabUrl("http://127.0.0.1:9696/torznab/api");
	manager.setProxyEnabled(true);
	manager.setProxyType("http");
	manager.setProxyHost("proxy.local");
	manager.setProxyPort(8080);
	manager.setProxyUsername("user");
	manager.save(configPath);
	manager.waitForAsyncOperations();

	ConfigManager restored;
	ASSERT_TRUE(restored.load(configPath));
	EXPECT_TRUE(restored.getTorznabEnabled());
	EXPECT_EQ(restored.getTorznabUrl(), "http://127.0.0.1:9696/torznab/api");
	EXPECT_TRUE(restored.getProxyEnabled());
	EXPECT_EQ(restored.getProxyType(), "http");
	EXPECT_EQ(restored.getProxyHost(), "proxy.local");
	EXPECT_EQ(restored.getProxyPort(), 8080);
	EXPECT_EQ(restored.getProxyUsername(), "user");
	EXPECT_EQ(restored.getConfig().dump().find("password"), std::string::npos);
	EXPECT_EQ(restored.getConfig().dump().find("api_key"), std::string::npos);
}

TEST_F(ConfigManagerTest, FillsMissingNestedDefaultsWithoutDroppingUnknownSettings)
{
	const std::string configPath = (testDir / "partial-settings.json").string();
	{
		std::ofstream file(configPath);
		file << R"({
			"version": 1,
			"settings": {
				"search": {"torznab_enabled": true},
				"custom_future_setting": 42
			}
		})";
	}

	ConfigManager manager;
	ASSERT_TRUE(manager.load(configPath));
	EXPECT_TRUE(manager.getTorznabEnabled());
	EXPECT_FALSE(manager.getTorznabUrl().empty());
	EXPECT_EQ(manager.getProxyPort(), 1080);
	EXPECT_EQ(manager.getConfig()["settings"]["custom_future_setting"], 42);
}

TEST_F(ConfigManagerTest, MigrateFromLegacyConfig)
{
	std::string configPath = (testDir / "legacy.json").string();

	// Create a legacy (version 0) config file
	{
		std::ofstream file(configPath);
		file << R"({
			"speed_limits": {
				"download": 2048000,
				"upload": 1024000
			},
			"download_path": "/legacy/path",
			"enable_dht": false
		})";
		file.close();
	}

	// Load it with ConfigManager
	ConfigManager manager;
	manager.load(configPath);

	// Should be migrated to version 1
	EXPECT_EQ(manager.getConfigVersion(), 3);

	// Old values should be preserved
	EXPECT_EQ(manager.getDownloadSpeedLimit(), 2048000);
	EXPECT_EQ(manager.getUploadSpeedLimit(), 1024000);
	EXPECT_EQ(manager.getDownloadPath(), "/legacy/path");
	EXPECT_FALSE(manager.getEnableDHT());

	// New defaults should be added
	EXPECT_TRUE(manager.getEnableUPnP());
	EXPECT_TRUE(manager.getEnableNATPMP());
}

TEST_F(ConfigManagerTest, ConfigVersionPersists)
{
	ConfigManager manager;
	std::string configPath = (testDir / "versioned.json").string();

	// Load default config and save
	manager.load(configPath);
	manager.save(configPath);
	manager.waitForAsyncOperations();

	// Load the saved file and check it has version
	std::ifstream file(configPath);
	json savedConfig;
	file >> savedConfig;
	file.close();

	EXPECT_TRUE(savedConfig.contains("version"));
	EXPECT_EQ(savedConfig["version"], 3);
}

TEST_F(ConfigManagerTest, Version2KeepsUserValuesAndGainsTheNewDefaults)
{
	const std::string path = (testDir / "v2.json").string();
	std::ofstream(path) << R"({"version":2,"theme":2,"custom":1,"settings":{"download_path":"/data","proxy":{"enabled":true,"host":"10.0.0.1","port":9050}},"ui":{"sidebar_width":300,"custom_ui":7}})";

	ConfigManager manager;
	ASSERT_TRUE(manager.load(path));
	EXPECT_EQ(manager.getConfigVersion(), 3);
	const PreferencesSettings settings = manager.getPreferencesSettings();
	EXPECT_EQ(settings.downloadPath, "/data");
	EXPECT_TRUE(settings.proxyEnabled);
	EXPECT_EQ(settings.proxyPort, 9050);
	EXPECT_EQ(settings.ui.sidebarWidth, 300);
	EXPECT_EQ(settings.engine, EngineLimits{});
	EXPECT_EQ(settings.bandwidth, BandwidthPlan{});
	EXPECT_TRUE(settings.watchedFolders.empty());

	// Saving preferences keeps the keys this version does not know.
	ASSERT_TRUE(manager.commitPreferences(settings));
	EXPECT_EQ(manager.getConfig()["custom"], 1);
	EXPECT_EQ(manager.getConfig()["ui"]["custom_ui"], 7);
}

TEST_F(ConfigManagerTest, AutomationSettingsSurviveARestart)
{
	const std::string path = (testDir / "automation.json").string();
	ConfigManager manager;
	manager.load(path);
	PreferencesSettings settings = manager.getPreferencesSettings();
	settings.engine = {51413, 500, 8, 12, 150};
	settings.bandwidth.scheduleEnabled = true;
	settings.bandwidth.profiles = {{"night", "Night", 0, 1048576}};
	settings.bandwidth.rules = {{0x1f, 23 * 60, 7 * 60, "night", false}};
	settings.watchedFolders = {{"/watch", "/downloads", WatchedFolderAction::Archive, "/archive", false, true, true}};
	settings.ui.sortField = 3;
	settings.ui.sortAscending = false;
	settings.ui.detailsCollapsed = true;
	ASSERT_TRUE(manager.savePreferencesCandidate(path, settings).get());

	ConfigManager restored;
	ASSERT_TRUE(restored.load(path));
	const PreferencesSettings saved = restored.getPreferencesSettings();
	EXPECT_EQ(saved.engine, settings.engine);
	EXPECT_EQ(saved.bandwidth, settings.bandwidth);
	EXPECT_EQ(saved.watchedFolders, settings.watchedFolders);
	EXPECT_EQ(saved.ui.sortField, 3);
	EXPECT_FALSE(saved.ui.sortAscending);
	EXPECT_TRUE(saved.ui.detailsCollapsed);
}

TEST_F(ConfigManagerTest, UnusableAutomationEntriesAreLeftOut)
{
	const std::string path = (testDir / "damaged-automation.json").string();
	std::ofstream(path) << R"({"version":3,"settings":{
		"connection":{"listen_port":99999,"max_connections":"many"},
		"bandwidth":{"schedule_enabled":true,
			"profiles":[{"id":"a","name":"A","download":-5},{"id":"a","name":"Twin"},{"name":"No id"},"text"],
			"rules":[{"days":127,"start":5000,"end":60,"profile":"a"},{"days":1,"profile":"missing"},{"days":0,"profile":"a"},3]},
		"watched_folders":[{"path":"/keep","action":"explode"},{"path":""},null]}})";

	ConfigManager manager;
	ASSERT_TRUE(manager.load(path));
	const PreferencesSettings settings = manager.getPreferencesSettings();
	EXPECT_EQ(settings.engine.listenPort, 65535);
	EXPECT_EQ(settings.engine.maxConnections, EngineLimits{}.maxConnections);
	ASSERT_EQ(settings.bandwidth.profiles.size(), 1U);
	EXPECT_EQ(settings.bandwidth.profiles.front().downloadLimit, 0);
	ASSERT_EQ(settings.bandwidth.rules.size(), 1U);
	EXPECT_LT(settings.bandwidth.rules.front().startMinute, BandwidthRule::minutesPerDay);
	ASSERT_EQ(settings.watchedFolders.size(), 1U);
	EXPECT_EQ(settings.watchedFolders.front().action, WatchedFolderAction::Keep);

	// A change elsewhere, such as the width of the sidebar, does not delete them.
	PreferencesSettings changed = settings;
	changed.ui.sortField = 2;
	ASSERT_TRUE(manager.commitPreferences(changed));
	EXPECT_EQ(manager.getConfig()["settings"]["bandwidth"]["rules"].size(), 4U);
	EXPECT_EQ(manager.getConfig()["settings"]["watched_folders"].size(), 3U);
	changed.watchedFolders.clear();
	ASSERT_TRUE(manager.commitPreferences(changed));
	EXPECT_TRUE(manager.getConfig()["settings"]["watched_folders"].empty());
}

TEST_F(ConfigManagerTest, LoadInvalidJson)
{
    ConfigManager manager;
    std::string configPath = (testDir / "invalid.json").string();

    // Create a file with invalid JSON
    {
        std::ofstream file(configPath);
        file << "{ \"key\": \"value\" "; // Missing closing brace
        file.close();
    }

    // Load config (should fail and use default)
    Result res = manager.load(configPath, true); // true for fullConfig validation
    EXPECT_FALSE(res.success);

    // Check if it fell back to defaults
    EXPECT_EQ(manager.getConfigVersion(), 3);
    EXPECT_EQ(manager.getDownloadSpeedLimit(), 0);
}

TEST_F(ConfigManagerTest, LoadInvalidConfigValues)
{
    ConfigManager manager;
    std::string configPath = (testDir / "invalid_values.json").string();

    // Create a file with valid JSON but invalid values
    {
        std::ofstream file(configPath);
        file << R"({
            "version": 1,
            "settings": {
                "speed_limits": {
                    "download": -100,
                    "upload": -50
                }
            }
        })";
        file.close();
    }

    // Load config (should fail validation and use default)
    Result res = manager.load(configPath, true);
    EXPECT_FALSE(res.success);

    // Check if it fell back to defaults
    EXPECT_EQ(manager.getDownloadSpeedLimit(), 0);
	EXPECT_EQ(manager.getUploadSpeedLimit(), 0);
}

TEST_F(ConfigManagerTest, RecoversFromBackupAfterPrimaryValidationFailure)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "schema_recovery.json").string();

	// The primary file is valid JSON but contains an invalid setting value.
	{
		std::ofstream file(configPath);
		file << R"({
            "version": 1,
            "settings": {
                "speed_limits": {"download": -1}
            }
        })";
	}
	{
		std::ofstream file(configPath + ".bak");
		file << R"({
            "version": 1,
            "settings": {
                "speed_limits": {"download": 2048},
                "download_path": "/recovered"
            }
        })";
	}

	ASSERT_TRUE(manager.load(configPath, true));
	EXPECT_EQ(manager.getDownloadSpeedLimit(), 2048);
	EXPECT_EQ(manager.getDownloadPath(), "/recovered");
}

TEST_F(ConfigManagerTest, LoadEmptyFile)
{
    ConfigManager manager;
    std::string configPath = (testDir / "empty.json").string();

    // Create an empty file
    {
        std::ofstream file(configPath);
        file.close();
    }

    // Load config (should fail parsing and use default)
    Result res = manager.load(configPath, true);
    EXPECT_FALSE(res.success);

    // Check if it fell back to defaults
    EXPECT_EQ(manager.getConfigVersion(), 3);
}

TEST_F(ConfigManagerTest, LoadTorrentsInvalidJson)
{
    ConfigManager manager;
    std::string configPath = (testDir / "invalid_torrents.json").string();

    // Create a file with invalid JSON
    {
        std::ofstream file(configPath);
        file << "{ \"torrents\": [ "; // Missing closing bracket/brace
        file.close();
    }

    std::vector<TorrentConfigData> torrents;
    Result res = manager.loadTorrents(configPath, torrents);
    EXPECT_FALSE(res.success);
	EXPECT_TRUE(torrents.empty());
}

TEST_F(ConfigManagerTest, IgnoresMalformedResumeDataAndKeepsFallbackIdentity)
{
	const std::string configPath = (testDir / "invalid-resume.json").string();
	{
		std::ofstream file(configPath);
		file << R"({
			"version": 2,
			"torrents": [{
				"magnet_uri": "magnet:?xt=urn:btih:0123456789012345678901234567890123456789",
				"save_path": "/downloads",
				"resume_data": "not-hex"
			}]
		})";
	}

	ConfigManager manager;
	std::vector<TorrentConfigData> torrents;
	ASSERT_TRUE(manager.loadTorrents(configPath, torrents));
	ASSERT_EQ(torrents.size(), 1u);
	EXPECT_TRUE(torrents.front().resumeData.empty());
	EXPECT_FALSE(torrents.front().magnetUri.empty());
}

TEST_F(ConfigManagerTest, RecoversTorrentsFromBackupAfterPrimaryParseFailure)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "torrents_recovery.json").string();

	{
		std::ofstream file(configPath);
		file << R"({"torrents": [)";
	}
	{
		std::ofstream file(configPath + ".bak");
		file << R"({
            "torrents": [{
                "magnet_uri": "magnet:?xt=urn:btih:0123456789012345678901234567890123456789",
                "save_path": "/downloads/recovered"
            }]
        })";
	}

	// This mirrors App startup: load() recovers the backup first, then the
	// torrent list is loaded through the same path.
	ASSERT_TRUE(manager.load(configPath, false));
	std::vector<TorrentConfigData> torrents;
	ASSERT_TRUE(manager.loadTorrents(configPath, torrents));
	ASSERT_EQ(torrents.size(), 1u);
	EXPECT_EQ(torrents[0].savePath, "/downloads/recovered");
}

TEST_F(ConfigManagerTest, AtomicSaveCreatesBackup)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "atomic.json").string();

	manager.setDownloadPath("/first");
	manager.save(configPath);
	manager.waitForAsyncOperations();
	manager.setDownloadPath("/second");
	manager.save(configPath);
	manager.waitForAsyncOperations();

	ASSERT_TRUE(fs::exists(configPath));
	ASSERT_TRUE(fs::exists(configPath + ".bak"));
	json current;
	json backup;
	std::ifstream(configPath) >> current;
	std::ifstream(configPath + ".bak") >> backup;
	EXPECT_EQ(current["settings"]["download_path"], "/second");
	EXPECT_EQ(backup["settings"]["download_path"], "/first");
}

TEST_F(ConfigManagerTest, RecoversFromBackupWhenPrimaryIsMissing)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "recoverable.json").string();
	manager.setDownloadPath("/stable");
	manager.save(configPath);
	manager.waitForAsyncOperations();
	manager.setDownloadPath("/new");
	manager.save(configPath);
	manager.waitForAsyncOperations();
	fs::remove(configPath);

	ConfigManager recovered;
	ASSERT_TRUE(recovered.load(configPath));
	EXPECT_EQ(recovered.getDownloadPath(), "/stable");
}

TEST_F(ConfigManagerTest, ConcurrentUpdatesRemainValidJson)
{
	ConfigManager manager;
	const std::string configPath = (testDir / "concurrent.json").string();
	std::atomic<bool> writerDone{false};
	std::thread writer([&]
						{
							for (int i = 0; i < 50; ++i)
							{
								manager.setDownloadPath("/downloads/" + std::to_string(i));
								manager.save(configPath);
							}
							writerDone = true;
						});
		while (!writerDone.load())
			std::this_thread::yield();
		writer.join();
	manager.waitForAsyncOperations();

	json saved;
	EXPECT_NO_THROW(std::ifstream(configPath) >> saved);
	EXPECT_TRUE(saved.contains("settings"));
}

TEST_F(ConfigManagerTest, PersistedTorrentSerialization)
{
	Utils::AppPaths::setOverrideExecutableDirectory(testDir);
	const auto marker = testDir / "portable.mode";
	std::ofstream(marker) << "";

	ConfigManager writer;
	PersistedTorrent torrent1{
		"magnet:?xt=urn:btih:1234567890abcdef1234567890abcdef12345678",
		"/tmp/downloads",
		"/tmp/fixture.torrent",
		{'a', 'b', 'c', 'd'}
	};

	writer.saveTorrents({torrent1});
	writer.waitForAsyncOperations();

	ConfigManager reader;
	std::vector<TorrentConfigData> loaded;
	const std::string torrentPath = Utils::AppPaths::torrentsConfigPath().string();
	ASSERT_TRUE(reader.loadTorrents(torrentPath, loaded));
	ASSERT_EQ(loaded.size(), 1u);
	EXPECT_EQ(loaded[0].magnetUri, torrent1.magnetUri);
	EXPECT_EQ(loaded[0].savePath, torrent1.savePath);
	EXPECT_EQ(loaded[0].torrentFilePath, torrent1.torrentFilePath);
	EXPECT_EQ(loaded[0].resumeData, torrent1.resumeData);

	std::error_code ec;
	std::filesystem::remove(marker, ec);
	Utils::AppPaths::resetPortableCache();
}

#include "FileUtils.hpp"

TEST_F(ConfigManagerTest, DurableWriteFileFlushesAndCreatesBackup)
{
	const auto target = testDir / "durable.txt";
	std::string error;
	ASSERT_TRUE(Utils::FileUtils::durableWriteFile(target, "initial content", error));

	{
		std::ifstream file1(target);
		std::string read1((std::istreambuf_iterator<char>(file1)), std::istreambuf_iterator<char>());
		EXPECT_EQ(read1, "initial content");
	}

	ASSERT_TRUE(Utils::FileUtils::durableWriteFile(target, "updated content", error));

	std::ifstream file2(target);
	std::string read2((std::istreambuf_iterator<char>(file2)), std::istreambuf_iterator<char>());
	EXPECT_EQ(read2, "updated content");

	const auto backup = target.string() + ".bak";
	EXPECT_TRUE(fs::exists(backup));
	std::ifstream backupFile(backup);
	std::string backupRead((std::istreambuf_iterator<char>(backupFile)), std::istreambuf_iterator<char>());
	EXPECT_EQ(backupRead, "initial content");
}

TEST_F(ConfigManagerTest, DurableWriteFileBackupRecoveryOnTargetCorruption)
{
	const auto target = testDir / "recovery.json";
	std::string error;
	ASSERT_TRUE(Utils::FileUtils::durableWriteFile(target, R"({"version": 2, "torrents": []})", error));
	ASSERT_TRUE(Utils::FileUtils::durableWriteFile(target, R"({"version": 2, "torrents": [{"magnet_uri": "magnet:?xt=urn:btih:abc"}]})", error));

	// Corrupt target file to test backup recovery fallback
	{
		std::ofstream corrupt(target, std::ios::trunc);
		corrupt << "{invalid json";
	}

	ConfigManager manager;
	std::vector<TorrentConfigData> loaded;
	ASSERT_TRUE(manager.loadTorrents(target.string(), loaded));
	EXPECT_EQ(loaded.size(), 0u);
}

TEST_F(ConfigManagerTest, RemovingLastTorrentDoesNotRestoreItFromBackup)
{
	Utils::AppPaths::setOverrideExecutableDirectory(testDir);
	std::ofstream(testDir / "portable.mode") << "";
	const std::string torrentPath = Utils::AppPaths::torrentsConfigPath().string();

	ConfigManager writer;
	writer.saveTorrents({{"magnet:?xt=urn:btih:1234567890abcdef1234567890abcdef12345678", "/tmp/downloads", "", {}}});
	writer.saveTorrents({});
	writer.waitForAsyncOperations();
	Utils::AppPaths::resetPortableCache();

	json saved;
	std::ifstream(torrentPath) >> saved;
	EXPECT_TRUE(saved["torrents"].is_array());
	ConfigManager reader;
	std::vector<TorrentConfigData> loaded;
	ASSERT_TRUE(reader.loadTorrents(torrentPath, loaded));
	EXPECT_TRUE(loaded.empty());
}

TEST_F(ConfigManagerTest, NullTorrentListFromOlderVersionsIsEmpty)
{
	const auto path = testDir / "torrents.json";
	std::ofstream(path) << R"({"version": 2, "torrents": null})";
	std::ofstream(path.string() + ".bak")
		<< R"({"version": 2, "torrents": [{"magnet_uri": "magnet:?xt=urn:btih:abc", "save_path": "/tmp"}]})";

	ConfigManager manager;
	std::vector<TorrentConfigData> loaded;
	ASSERT_TRUE(manager.loadTorrents(path.string(), loaded));
	EXPECT_TRUE(loaded.empty());
}

TEST_F(ConfigManagerTest, WronglyTypedSettingsFallBackWithoutLosingValidOnes)
{
	const auto path = testDir / "settings.json";
	std::ofstream(path) << R"({
		"version": "2",
		"settings": {
			"speed_limits": {"download": 4096, "upload": 0},
			"download_path": 12,
			"enable_dht": "yes",
			"enable_upnp": false,
			"search": [],
			"proxy": {"enabled": "no", "host": "proxy.test", "port": "1080"},
			"unknown": "kept"
		},
		"favorites": [42, {"name": 42}, {"name": "valid", "seeders": "many", "size_bytes": 7}]
	})";

	ConfigManager manager;
	ASSERT_TRUE(manager.load(path.string()));
	EXPECT_EQ(manager.getConfigVersion(), 3);
	EXPECT_EQ(manager.getDownloadPath(), "~/Downloads");
	EXPECT_TRUE(manager.getEnableDHT());
	EXPECT_FALSE(manager.getTorznabEnabled());
	// An unreadable proxy state must never turn into direct connections.
	EXPECT_TRUE(manager.getProxyEnabled());
	EXPECT_EQ(manager.getProxyPort(), 1080);
	EXPECT_NO_THROW(manager.getPreferencesSettings());

	// Valid neighbours are untouched.
	EXPECT_EQ(manager.getDownloadSpeedLimit(), 4096);
	EXPECT_FALSE(manager.getEnableUPnP());
	EXPECT_EQ(manager.getProxyHost(), "proxy.test");
	EXPECT_EQ(manager.getConfig()["settings"]["unknown"], "kept");

	std::vector<TorrentSearchResult> favorites;
	std::vector<std::string> history;
	ASSERT_NO_THROW(manager.loadFavoritesAndHistory(favorites, history));
	ASSERT_EQ(favorites.size(), 1u);
	EXPECT_EQ(favorites.front().name, "valid");
	EXPECT_EQ(favorites.front().seeders, 0);
	EXPECT_EQ(favorites.front().sizeBytes, 7u);
}

#ifndef _WIN32
TEST_F(ConfigManagerTest, UnreadableTorrentListIsNotOverwrittenWhenItCannotBeRenamed)
{
	if (geteuid() == 0)
		GTEST_SKIP() << "Directory permissions do not apply to root";
	Utils::AppPaths::setOverrideExecutableDirectory(testDir);
	std::ofstream(testDir / "portable.mode") << "";
	const auto path = Utils::AppPaths::torrentsConfigPath();
	Utils::AppPaths::resetPortableCache();
	fs::create_directories(path.parent_path());
	std::ofstream(path) << "{ broken";

	ConfigManager manager;
	fs::permissions(path.parent_path(), fs::perms::owner_read | fs::perms::owner_exec);
	const Result quarantine = manager.quarantineTorrents(path.string());
	fs::permissions(path.parent_path(), fs::perms::owner_all);
	ASSERT_FALSE(quarantine);

	Utils::AppPaths::setOverrideExecutableDirectory(testDir);
	manager.saveTorrents({});
	manager.waitForAsyncOperations();
	Utils::AppPaths::resetPortableCache();

	// The save retried the rename first, so the old content survives.
	bool kept = false;
	for (const auto &entry : fs::directory_iterator(path.parent_path()))
	{
		if (entry.path().filename().string().find("torrents.json.corrupt-") != 0)
			continue;
		std::ifstream file(entry.path());
		kept = std::string(std::istreambuf_iterator<char>(file), {}) == "{ broken";
	}
	EXPECT_TRUE(kept);
	json saved;
	std::ifstream(path) >> saved;
	EXPECT_TRUE(saved["torrents"].is_array());
}
#endif

TEST_F(ConfigManagerTest, UnchangedTorrentListIsNotRewritten)
{
	Utils::AppPaths::setOverrideExecutableDirectory(testDir);
	std::ofstream(testDir / "portable.mode") << "";
	const auto path = Utils::AppPaths::torrentsConfigPath();
	const PersistedTorrent torrent{"magnet:?xt=urn:btih:1234567890abcdef1234567890abcdef12345678", "/tmp/a", "", {'x'}};
	ConfigManager manager;
	manager.saveTorrents({torrent});
	manager.waitForAsyncOperations();
	const auto past = fs::last_write_time(path) - std::chrono::hours(1);
	fs::last_write_time(path, past);
	const auto written = fs::last_write_time(path);

	manager.saveTorrents({torrent});
	manager.waitForAsyncOperations();
	EXPECT_EQ(fs::last_write_time(path), written);

	// A change, or a deleted file, is written again.
	auto moved = torrent;
	moved.savePath = "/tmp/b";
	manager.saveTorrents({moved});
	manager.waitForAsyncOperations();
	EXPECT_NE(fs::last_write_time(path), written);
	fs::remove(path);
	manager.saveTorrents({moved});
	manager.waitForAsyncOperations();
	EXPECT_TRUE(fs::exists(path));
	Utils::AppPaths::resetPortableCache();
}

TEST_F(ConfigManagerTest, CleansOrphanedTempFilesOnLoad)
{
	const auto target = testDir / "orphaned.json";
	const auto orphanedTmp1 = testDir / "orphaned.json.tmp";
	const auto orphanedTmp2 = testDir / "orphaned.json.tmp.12345";

	{
		std::ofstream(target) << R"({"version": 2})";
		std::ofstream(orphanedTmp1) << "partial data 1";
		std::ofstream(orphanedTmp2) << "partial data 2";
	}

	ASSERT_TRUE(fs::exists(orphanedTmp1));
	ASSERT_TRUE(fs::exists(orphanedTmp2));

	ConfigManager manager;
	ASSERT_TRUE(manager.load(target.string(), true));

	EXPECT_FALSE(fs::exists(orphanedTmp1));
	EXPECT_FALSE(fs::exists(orphanedTmp2));
	EXPECT_TRUE(fs::exists(target));
}
