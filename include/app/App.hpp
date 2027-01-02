#pragma once

#include "BandwidthController.hpp"
#include "ConfigManager.hpp"
#include "TorrentManager.hpp"
#include "SearchEngine.hpp"
#include "SystemUtils.hpp"
#include "WatchedFolderService.hpp"

class App
{
public:
	App();
	~App();

	Result initialize();
	void shutdown();

	// Applies the speed limits, their schedule and the watched folders. Also
	// called each time the preferences are saved.
	Result applyAutomation(const PreferencesSettings &settings);

	ConfigManager &torrentsConfigManager() { return torrentsConfigManager_; }
	ConfigManager &settingsConfigManager() { return settingsConfigManager_; }
	TorrentManager &torrentManager() { return torrentManager_; }
	SearchEngine &searchEngine() { return searchEngine_; }
	Utils::SystemUtils::SystemOpener &systemOpener() { return systemOpener_; }
	BandwidthController &bandwidth() { return bandwidth_; }
	WatchedFolderService &watchedFolders() { return watchedFolders_; }

private:
	static WatchedFolderOptions watchedFolderOptions();
	// Waits until the list is on the disk. Not for the UI thread.
	Result saveTorrentList();

	ConfigManager torrentsConfigManager_;
	ConfigManager settingsConfigManager_;
	// The network starts once initialize() has applied the saved settings.
	TorrentManager torrentManager_{TorrentManager::NetworkStart::Deferred};
	SearchEngine searchEngine_;
	Utils::SystemUtils::SystemOpener systemOpener_;
	BandwidthController bandwidth_;
	// Last, so that its thread stops before the services it uses.
	WatchedFolderService watchedFolders_;
	bool initialized_ = false;
};
