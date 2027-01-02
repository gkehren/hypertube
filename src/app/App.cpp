#include "App.hpp"
#include "AppPaths.hpp"
#include "CredentialStore.hpp"
#include "Logger.hpp"
#include <iostream>
#include <cstdlib>

App::App()
	: bandwidth_([this](int downloadLimit, int uploadLimit) {
		torrentManager_.setDownloadSpeedLimit(downloadLimit);
		torrentManager_.setUploadSpeedLimit(uploadLimit);
	}),
	watchedFolders_([this](const std::string &torrentPath, const std::string &downloadPath, bool startPaused) {
		TorrentAddOptions options;
		options.startPaused = startPaused;
		return torrentManager_.addTorrent(torrentPath,
			downloadPath.empty() ? settingsConfigManager_.getDownloadPath() : downloadPath, options);
	}, [this] { return saveTorrentList(); }, watchedFolderOptions())
{
}

WatchedFolderOptions App::watchedFolderOptions()
{
	WatchedFolderOptions options;
	options.historyFile = Utils::AppPaths::dataDirectory() / "watched-files.txt";
	return options;
}

Result App::saveTorrentList()
{
	std::vector<ManagedTorrent> snapshot;
	if (const Result resume = torrentManager_.getPersistenceSnapshot(snapshot, std::chrono::seconds(5), true); !resume)
		return resume;
	return torrentsConfigManager_.saveTorrents(torrentManager_.toPersistedTorrents(snapshot)).get();
}

Result App::applyAutomation(const PreferencesSettings &settings)
{
	if (const Result plan = BandwidthController::validate(settings.bandwidth); !plan)
		return plan;
	if (const Result folders = WatchedFolderService::validate(settings.watchedFolders); !folders)
		return folders;
	bandwidth_.configure(settings.downloadSpeedLimit, settings.uploadSpeedLimit, settings.bandwidth);
	watchedFolders_.configure(settings.watchedFolders);
	return Result::Success();
}

Result App::initialize()
{
	if (initialized_)
		return Result::Success();

	Result dirResult = Utils::AppPaths::ensureDirectories();
	Utils::Logger::initialize(Utils::AppPaths::logFilePath());
	if (!dirResult)
	{
		Utils::Logger::error("app", "Failed to create application directories: " + dirResult.message);
		return dirResult;
	}
	Utils::Logger::info("app", "Starting Hypertube");
	initialized_ = true;

	// Load settings before restoring torrents so session behavior is effective
	// from the first network operation.
	const auto torrentsConfigPath = Utils::AppPaths::torrentsConfigPath();
	const auto settingsConfigPath = Utils::AppPaths::settingsConfigPath();
	Result settingsLoadResult = settingsConfigManager_.load(settingsConfigPath.string());
	if (!settingsLoadResult)
		std::cerr << "Warning: " << settingsLoadResult.message << std::endl;
	const PreferencesSettings settings = settingsConfigManager_.getPreferencesSettings();
	torrentManager_.configureEngine(settings.engine);
	bandwidth_.configure(settings.downloadSpeedLimit, settings.uploadSpeedLimit, settings.bandwidth);
	const auto proxyCred = Utils::CredentialStore::load("proxy_password");
	const bool proxyEnabled = settingsConfigManager_.getProxyEnabled();
	const std::string proxyType = settingsConfigManager_.getProxyType();
	const std::string proxyHost = settingsConfigManager_.getProxyHost();
	const int proxyPort = settingsConfigManager_.getProxyPort();
	const std::string proxyUsername = settingsConfigManager_.getProxyUsername();
	const std::string proxyPassword = proxyCred.secret;
	torrentManager_.setProxyConfig(proxyHost, proxyPort, proxyUsername, proxyPassword,
		proxyEnabled ? (proxyType == "http" ? 2 : 1) : 0);
	Result searchProxyResult = searchEngine_.setProxyConfig(
		proxyEnabled, proxyType, proxyHost, proxyPort, proxyUsername, proxyPassword);
	if (proxyEnabled && !searchProxyResult)
	{
		// The user asked for a proxy: stay offline rather than connect directly.
		// Applying valid preferences starts the network.
		const std::string reason = "The proxy is enabled but its configuration is invalid: "
			+ searchProxyResult.message + ". Check Preferences.";
		Utils::Logger::error("app", reason + " Network access is disabled.");
		searchEngine_.blockRequests(reason);
	}
	else
	{
		// Discovery and listening start only once the proxy is in place.
		torrentManager_.configureDiscovery(
			settingsConfigManager_.getEnableDHT(),
			settingsConfigManager_.getEnableUPnP(),
			settingsConfigManager_.getEnableNATPMP());
		torrentManager_.startNetwork();
	}
	if (settingsConfigManager_.getTorznabEnabled())
	{
		const auto apiKeyCred = Utils::CredentialStore::load("torznab_api_key");
		const char *environmentApiKey = std::getenv("HYPERTUBE_TORZNAB_API_KEY");
		const std::string apiKey = apiKeyCred.hasSecret() ? apiKeyCred.secret : (environmentApiKey ? environmentApiKey : "");
		Result providerResult = searchEngine_.configureTorznabProvider(
			settingsConfigManager_.getTorznabUrl(), apiKey);
		if (!providerResult)
		{
			// Report the problem on each search instead of sending the queries
			// to a service the user did not choose.
			const std::string reason = "Torznab is enabled but its configuration is invalid: "
				+ providerResult.message + ". Check Preferences.";
			Utils::Logger::error("search", reason);
			searchEngine_.registerSearchProvider("torznab",
				[reason](const SearchQuery &, SearchResponse &, const std::function<bool()> &) {
					return Result::Failure(reason, ResultCode::InvalidInput);
				});
		}
		searchEngine_.setActiveSearchProvider("torznab");
	}

	// Load torrents configuration
	Result configLoadResult = torrentsConfigManager_.load(torrentsConfigPath.string(), false);
	if (!configLoadResult)
	{
		std::cerr << "Warning: " << configLoadResult.message << std::endl;
	}

	// Load torrents from config
	std::vector<TorrentConfigData> torrents;
	Result torrentsLoadResult = torrentsConfigManager_.loadTorrents(torrentsConfigPath.string(), torrents);
	if (torrentsLoadResult)
	{
		torrentManager_.addTorrentsFromConfig(torrents);
	}
	else
	{
		std::cerr << "Warning: " << torrentsLoadResult.message << std::endl;
		Utils::Logger::error("config", torrentsLoadResult.message);
		Result quarantineResult = torrentsConfigManager_.quarantineTorrents(torrentsConfigPath.string());
		if (!quarantineResult)
			Utils::Logger::error("config", quarantineResult.message);
	}

	// Load favorites and search history
	searchEngine_.loadFavoritesAndHistory(settingsConfigManager_);

	// Last: the saved torrents must be known to recognize the duplicates.
	if (const Result automation = applyAutomation(settings); !automation)
		Utils::Logger::error("config", "Watched folders and the bandwidth schedule are off until they are fixed in Preferences: "
			+ automation.message);
	return Result::Success();
}

App::~App()
{
	shutdown();
}

void App::shutdown()
{
	Utils::CredentialStore::shutdown();
	// No torrent may be added after the list has been saved.
	watchedFolders_.stop();
	if (!initialized_)
		return;
	initialized_ = false;

	// Ensure no search worker can outlive the UI objects it was initiated from.
	searchEngine_.shutdown();
	std::vector<ManagedTorrent> persistenceSnapshot;
	Result resumeResult = torrentManager_.getPersistenceSnapshot(persistenceSnapshot);
	if (!resumeResult)
		Utils::Logger::warning("torrent", resumeResult.message);
	torrentsConfigManager_.saveTorrents(torrentManager_.toPersistedTorrents(persistenceSnapshot));

	// Save favorites and search history
	searchEngine_.saveFavoritesAndHistory(settingsConfigManager_);

	// Wait for background save worker threads to finish writing files
	torrentsConfigManager_.waitForAsyncOperations();
	settingsConfigManager_.waitForAsyncOperations();
	Utils::Logger::info("app", "Shutting down Hypertube");
}
