#include "ConfigManager.hpp"
#include "SearchEngine.hpp"
#include "AppPaths.hpp"
#include "Logger.hpp"
#include "FileUtils.hpp"
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <system_error>
#include <type_traits>
#include <unordered_map>

namespace
{
constexpr int maxThemeIndex = 7;

std::string encodeHex(const std::vector<char> &data)
{
	static constexpr char digits[] = "0123456789abcdef";
	std::string encoded;
	encoded.reserve(data.size() * 2);
	for (const unsigned char byte : data)
	{
		encoded.push_back(digits[byte >> 4]);
		encoded.push_back(digits[byte & 0x0f]);
	}
	return encoded;
}

bool decodeHex(const std::string &encoded, std::vector<char> &data)
{
	static constexpr std::size_t maxResumeDataSize = 16 * 1024 * 1024;
	if (encoded.size() % 2 != 0 || encoded.size() / 2 > maxResumeDataSize)
		return false;
	auto value = [](char character) -> int
	{
		if (character >= '0' && character <= '9') return character - '0';
		if (character >= 'a' && character <= 'f') return character - 'a' + 10;
		if (character >= 'A' && character <= 'F') return character - 'A' + 10;
		return -1;
	};
	data.clear();
	data.reserve(encoded.size() / 2);
	for (std::size_t index = 0; index < encoded.size(); index += 2)
	{
		const int high = value(encoded[index]);
		const int low = value(encoded[index + 1]);
		if (high < 0 || low < 0)
		{
			data.clear();
			return false;
		}
		data.push_back(static_cast<char>((high << 4) | low));
	}
	return true;
}

bool hasCompatibleType(const json &value, const json &reference)
{
	return value.type() == reference.type() || (value.is_number() && reference.is_number());
}

// Read an optional field, leaving the destination unchanged when the stored
// value has an unexpected type.
template <typename T>
void readField(const json &source, const char *key, T &destination)
{
	const auto field = source.find(key);
	if (field == source.end())
		return;
	if constexpr (std::is_same_v<T, std::string>)
	{
		if (field->is_string())
			destination = field->template get<std::string>();
	}
	else if (field->is_number())
		destination = field->template get<T>();
}

// Fill missing values, and replace values whose type cannot be used. Unknown
// keys and valid user values are preserved.
void applyMissingDefaults(json &target, const json &defaults)
{
	if (!target.is_object() || !defaults.is_object())
		return;
	for (const auto &[key, value] : defaults.items())
	{
		if (!target.contains(key))
			target[key] = value;
		else if (!hasCompatibleType(target[key], value))
		{
			Utils::Logger::warning("config", "Setting '" + key + "' has an invalid type; using its default value");
			target[key] = value;
		}
		else if (target[key].is_object() && value.is_object())
			applyMissingDefaults(target[key], value);
	}
}

bool writeJsonAtomically(const std::string &path, const json &data, std::string &errorMessage)
{
	return Utils::FileUtils::durableWriteFile(path, data.dump(4) + "\n", errorMessage);
}

constexpr std::size_t maxBandwidthProfiles = 32;
constexpr std::size_t maxBandwidthRules = 64;
constexpr std::size_t maxWatchedFolders = 32;

int boundedInt(const json &source, const char *key, int fallback, int minimum, int maximum)
{
	int value = fallback;
	readField(source, key, value);
	return std::clamp(value, minimum, maximum);
}

bool readBool(const json &source, const char *key, bool fallback)
{
	const auto field = source.find(key);
	return field != source.end() && field->is_boolean() ? field->get<bool>() : fallback;
}

json automationToJson(const BandwidthPlan &plan)
{
	json profiles = json::array();
	for (const auto &profile : plan.profiles)
		profiles.push_back({{"id", profile.id}, {"name", profile.name},
			{"download", std::max(profile.downloadLimit, 0)}, {"upload", std::max(profile.uploadLimit, 0)}});
	json rules = json::array();
	for (const auto &rule : plan.rules)
		rules.push_back({{"days", rule.days}, {"start", rule.startMinute}, {"end", rule.endMinute},
			{"profile", rule.profileId}, {"enabled", rule.enabled}});
	return {{"schedule_enabled", plan.scheduleEnabled}, {"profiles", std::move(profiles)}, {"rules", std::move(rules)}};
}

// Entries edited by hand are untrusted. One that cannot be used is left out
// instead of rejecting the whole file.
BandwidthPlan bandwidthFromJson(const json &source)
{
	BandwidthPlan plan;
	plan.scheduleEnabled = readBool(source, "schedule_enabled", false);
	if (const auto profiles = source.find("profiles"); profiles != source.end() && profiles->is_array())
	{
		for (const auto &entry : *profiles)
		{
			if (!entry.is_object() || plan.profiles.size() >= maxBandwidthProfiles)
				continue;
			BandwidthProfile profile;
			readField(entry, "id", profile.id);
			readField(entry, "name", profile.name);
			profile.downloadLimit = boundedInt(entry, "download", 0, 0, std::numeric_limits<int>::max());
			profile.uploadLimit = boundedInt(entry, "upload", 0, 0, std::numeric_limits<int>::max());
			const bool duplicate = std::any_of(plan.profiles.begin(), plan.profiles.end(),
				[&profile](const BandwidthProfile &other) { return other.id == profile.id; });
			if (!profile.id.empty() && !profile.name.empty() && !duplicate)
				plan.profiles.push_back(std::move(profile));
		}
	}
	if (const auto rules = source.find("rules"); rules != source.end() && rules->is_array())
	{
		for (const auto &entry : *rules)
		{
			if (!entry.is_object() || plan.rules.size() >= maxBandwidthRules)
				continue;
			BandwidthRule rule;
			rule.days = static_cast<std::uint8_t>(boundedInt(entry, "days", 0, 0, 0x7f));
			rule.startMinute = boundedInt(entry, "start", 0, 0, BandwidthRule::minutesPerDay - 1);
			rule.endMinute = boundedInt(entry, "end", 0, 0, BandwidthRule::minutesPerDay - 1);
			readField(entry, "profile", rule.profileId);
			rule.enabled = readBool(entry, "enabled", true);
			const bool known = std::any_of(plan.profiles.begin(), plan.profiles.end(),
				[&rule](const BandwidthProfile &profile) { return profile.id == rule.profileId; });
			if (rule.days != 0 && known)
				plan.rules.push_back(std::move(rule));
		}
	}
	return plan;
}

const char *watchedFolderActionName(WatchedFolderAction action)
{
	switch (action)
	{
	case WatchedFolderAction::Archive: return "archive";
	case WatchedFolderAction::Delete: return "delete";
	case WatchedFolderAction::Keep: break;
	}
	return "keep";
}

json watchedFoldersToJson(const std::vector<WatchedFolder> &folders)
{
	json result = json::array();
	for (const auto &folder : folders)
		result.push_back({{"path", folder.path}, {"download_path", folder.downloadPath},
			{"action", watchedFolderActionName(folder.action)}, {"archive_path", folder.archivePath},
			{"enabled", folder.enabled}, {"recursive", folder.recursive}, {"start_paused", folder.startPaused}});
	return result;
}

std::vector<WatchedFolder> watchedFoldersFromJson(const json &source)
{
	std::vector<WatchedFolder> folders;
	if (!source.is_array())
		return folders;
	for (const auto &entry : source)
	{
		if (!entry.is_object() || folders.size() >= maxWatchedFolders)
			continue;
		WatchedFolder folder;
		readField(entry, "path", folder.path);
		if (folder.path.empty())
			continue;
		readField(entry, "download_path", folder.downloadPath);
		readField(entry, "archive_path", folder.archivePath);
		std::string action;
		readField(entry, "action", action);
		// An unknown action keeps the file, which is the only harmless choice.
		folder.action = action == "archive" ? WatchedFolderAction::Archive
			: action == "delete" ? WatchedFolderAction::Delete : WatchedFolderAction::Keep;
		folder.enabled = readBool(entry, "enabled", true);
		folder.recursive = readBool(entry, "recursive", false);
		folder.startPaused = readBool(entry, "start_paused", false);
		folders.push_back(std::move(folder));
	}
	return folders;
}

void applyPreferencesToJson(json &config, const PreferencesSettings &settings)
{
	if (!config.is_object())
		config = json::object();
	if (!config.contains("version"))
		config["version"] = ConfigManager::CURRENT_CONFIG_VERSION;
	config["theme"] = std::clamp(settings.theme, 0, maxThemeIndex);
	if (!config.contains("settings") || !config["settings"].is_object())
		config["settings"] = json::object();
	auto &target = config["settings"];
	target["speed_limits"]["download"] = std::max(settings.downloadSpeedLimit, 0);
	target["speed_limits"]["upload"] = std::max(settings.uploadSpeedLimit, 0);
	target["download_path"] = settings.downloadPath;
	target["enable_dht"] = settings.enableDht;
	target["enable_upnp"] = settings.enableUpnp;
	target["enable_natpmp"] = settings.enableNatPmp;
	target["search"]["torznab_enabled"] = settings.torznabEnabled;
	target["search"]["torznab_url"] = settings.torznabUrl;
	target["proxy"]["enabled"] = settings.proxyEnabled;
	target["proxy"]["type"] = settings.proxyType == "http" ? "http" : "socks5";
	target["proxy"]["host"] = settings.proxyHost;
	target["proxy"]["port"] = std::clamp(settings.proxyPort, 1, 65535);
	target["proxy"]["username"] = settings.proxyUsername;
	target["connection"]["listen_port"] = std::clamp(settings.engine.listenPort, 1, 65535);
	target["connection"]["max_connections"] = std::clamp(settings.engine.maxConnections, 2, 65535);
	target["queue"]["max_active_downloads"] = std::clamp(settings.engine.maxActiveDownloads, 1, 1000);
	target["queue"]["max_active_seeds"] = std::clamp(settings.engine.maxActiveSeeds, 1, 1000);
	target["queue"]["seed_ratio_percent"] = std::clamp(settings.engine.seedRatioPercent, 0, 1000000);
	// Left as they are when nothing changed: an entry that cannot be used, such as
	// a rule edited by hand with a wrong profile, must survive a layout change.
	if (!target.contains("bandwidth") || bandwidthFromJson(target["bandwidth"]) != settings.bandwidth)
		target["bandwidth"] = automationToJson(settings.bandwidth);
	if (!target.contains("watched_folders") || watchedFoldersFromJson(target["watched_folders"]) != settings.watchedFolders)
		target["watched_folders"] = watchedFoldersToJson(settings.watchedFolders);
	if (!config.contains("ui") || !config["ui"].is_object())
		config["ui"] = json::object();
	auto &ui = config["ui"];
	ui["sidebar_width"] = std::clamp(settings.ui.sidebarWidth, 120, 600);
	ui["bottom_panel_height"] = std::clamp(settings.ui.bottomPanelHeight, 120, 1000);
	ui["sidebar_collapsed"] = settings.ui.sidebarCollapsed;
	ui["selected_main_tab"] = std::max(settings.ui.selectedMainTab, 0);
	ui["selected_details_tab"] = std::max(settings.ui.selectedDetailsTab, 0);
	ui["details_collapsed"] = settings.ui.detailsCollapsed;
	ui["sort_field"] = std::max(settings.ui.sortField, 0);
	ui["sort_ascending"] = settings.ui.sortAscending;
}
} // namespace

ConfigManager::ConfigManager()
{
	saveThread = std::thread(&ConfigManager::workerLoop, this);
}

ConfigManager::~ConfigManager()
{
	{
		std::lock_guard<std::mutex> lock(queueMutex);
		stopWorker = true;
	}
	queueCv.notify_one();
	if (saveThread.joinable())
	{
		saveThread.join();
	}
}

void ConfigManager::workerLoop()
{
	while (true)
	{
		SaveRequest req;
		{
			std::unique_lock<std::mutex> lock(queueMutex);
			queueCv.wait(lock, [this] { return stopWorker || !saveQueue.empty(); });

			if (saveQueue.empty() && stopWorker)
			{
				return;
			}

			if (!saveQueue.empty())
			{
				req = std::move(saveQueue.front());
				saveQueue.pop();
			}
			else
			{
				continue;
			}
		}

		// Perform I/O outside the queue lock. A temporary file and backup keep
		// the last valid configuration usable after an interruption or crash.
		Result result = Result::Success();
		try
		{
			std::string errorMessage;
			if (req.torrents)
				result = writeTorrentList(req.path, *req.torrents);
			else if (!writeJsonAtomically(req.path, req.data, errorMessage))
				result = Result::Failure(errorMessage, ResultCode::Storage, true);
		}
		catch (const std::exception &e)
		{
			result = Result::Failure(e.what(), ResultCode::Storage);
		}
		if (!result)
		{
			std::cerr << "Failed to save configuration '" << req.path << "': " << result.message << std::endl;
			Utils::Logger::error("config", "Failed to save '" + req.path + "': " + result.message);
		}
		if (req.completion)
			req.completion->set_value(result);

		{
			// Under the mutex, or waitForAsyncOperations() can miss the wakeup.
			std::lock_guard<std::mutex> lock(queueMutex);
			activeJobs--;
		}
		queueCv.notify_all();
	}
}

SaveHandle ConfigManager::enqueueSave(const std::string& path, json data)
{
	return enqueue({path, std::move(data), nullptr, std::nullopt});
}

SaveHandle ConfigManager::enqueue(SaveRequest request)
{
	auto completion = std::make_shared<std::promise<Result>>();
	SaveHandle handle = completion->get_future().share();
	{
		std::lock_guard<std::mutex> lock(queueMutex);
		activeJobs++;
		request.completion = completion;
		saveQueue.push(std::move(request));
	}
	queueCv.notify_one();
	return handle;
}

json ConfigManager::createDefaultConfig() const
{
	json defaultConfig = {
		{"version", CURRENT_CONFIG_VERSION},
		{"settings", {
			{"speed_limits", {
				{"download", 0},
				{"upload", 0}
			}},
			{"download_path", "~/Downloads"},
			{"enable_dht", true},
			{"enable_upnp", true},
			{"enable_natpmp", true},
			{"search", {
				{"torznab_enabled", false},
				{"torznab_url", "http://127.0.0.1:9696/api/v1/indexer/all/results/torznab/api"}
			}},
			{"proxy", {
				{"enabled", false},
				{"type", "socks5"},
				{"host", "127.0.0.1"},
				{"port", 1080},
				{"username", ""}
			}},
			{"connection", {
				{"listen_port", EngineLimits{}.listenPort},
				{"max_connections", EngineLimits{}.maxConnections}
			}},
			{"queue", {
				{"max_active_downloads", EngineLimits{}.maxActiveDownloads},
				{"max_active_seeds", EngineLimits{}.maxActiveSeeds},
				{"seed_ratio_percent", EngineLimits{}.seedRatioPercent}
			}},
			{"bandwidth", automationToJson({})},
			{"watched_folders", json::array()}
		}},
		{"ui", {
			{"sidebar_width", 240},
			{"bottom_panel_height", 300},
			{"sidebar_collapsed", false},
			{"selected_main_tab", 0},
			{"selected_details_tab", 0},
			{"details_collapsed", false},
			{"sort_field", 0},
			{"sort_ascending", true}
		}}
	};
	return defaultConfig;
}

Result ConfigManager::load(const std::string &path, bool fullConfig)
{
	json loadedConfig;
	const auto defaultConfig = [&]()
	{
		std::lock_guard<std::mutex> lock(configMutex);
		config = fullConfig ? createDefaultConfig() : json{{"torrents", json::array()}};
	};

	bool fileFound = false;
	bool loaded = false;
	std::string loadError;
	std::vector<std::filesystem::path> candidates;
	if (!path.empty())
	{
		std::filesystem::path targetPath(path);
		std::error_code ec;
		auto parent = targetPath.parent_path();
		if (parent.empty()) parent = ".";
		if (std::filesystem::exists(parent, ec))
		{
			const std::string baseName = targetPath.filename().string();
			for (const auto &entry : std::filesystem::directory_iterator(parent, ec))
			{
				if (!entry.is_regular_file(ec)) continue;
				const std::string filename = entry.path().filename().string();
				if (filename.rfind(baseName + ".tmp", 0) == 0)
				{
					std::filesystem::remove(entry.path(), ec);
					Utils::Logger::info("config", "Removed orphaned temporary write candidate: " + entry.path().string());
				}
			}
		}

		candidates.emplace_back(path);
		candidates.emplace_back(std::filesystem::path(path).string() + ".bak");
	}
	for (const auto &candidate : candidates)
	{
		std::ifstream file(candidate);
		if (!file.is_open())
			continue;
		fileFound = true;
		try
		{
			json candidateConfig;
			file >> candidateConfig;

			if (fullConfig)
			{
				// Validate each candidate before accepting it. A syntactically valid
				// primary file can still be corrupt at the schema/value level, in
				// which case the backup must get a chance to recover the state.
				std::lock_guard<std::mutex> lock(configMutex);
				json previousConfig = config;
				config = candidateConfig;
				try
				{
					if (!validateConfig())
					{
						config = std::move(previousConfig);
						loadError = "Invalid configuration in: " + candidate.string();
						Utils::Logger::warning("config", loadError);
						continue;
					}
				}
				catch (...)
				{
					config = std::move(previousConfig);
					throw;
				}
				config = std::move(previousConfig);
			}

			loadedConfig = std::move(candidateConfig);
			loaded = true;
			if (candidate.extension() == ".bak")
				Utils::Logger::warning("config", "Loading backup configuration: " + candidate.string());
			break;
		}
		catch (const json::parse_error &e)
		{
			loadError = "Failed to parse configuration file: " + std::string(e.what());
		}
		catch (const std::exception &e)
		{
			loadError = "Error loading configuration: " + std::string(e.what());
		}
	}

	if (!loaded)
	{
		defaultConfig();
		if (!fileFound)
			return Result::Success();
		Utils::Logger::error("config", loadError + ". Using default values.");
		return Result::Failure(loadError + ". Using default values.");
	}

	try
	{
		std::lock_guard<std::mutex> lock(configMutex);
		config = std::move(loadedConfig);

		if (fullConfig)
		{
			// Check if config needs migration
			int currentVersion = config.contains("version") && config["version"].is_number_integer() ? config["version"].get<int>() : 0;
			if (currentVersion < CURRENT_CONFIG_VERSION)
			{
				migrateConfigUnlocked(currentVersion, CURRENT_CONFIG_VERSION);
			}
			// Ensure all default settings exist
			ensureDefaultConfigUnlocked();
		}

		return Result::Success();
	}
	catch (const std::exception &e)
	{
		defaultConfig();
		return Result::Failure("Error loading configuration: " + std::string(e.what()) + ". Using default values.");
	}
}

void ConfigManager::save(const std::string &path)
{
	json configSnapshot;
	{
		std::lock_guard<std::mutex> lock(configMutex);

		// Ensure version is always present before saving
		if (!config.contains("version"))
		{
			config["version"] = CURRENT_CONFIG_VERSION;
		}

		configSnapshot = config;
	}

	// Enqueue async save
	enqueueSave(path, std::move(configSnapshot));
}

PreferencesSettings ConfigManager::getPreferencesSettings() const
{
	PreferencesSettings settings;
	std::lock_guard<std::mutex> lock(configMutex);
	const json empty = json::object();
	const json &root = config.contains("settings") && config["settings"].is_object() ? config["settings"] : empty;
	const json &speed = root.contains("speed_limits") && root["speed_limits"].is_object() ? root["speed_limits"] : empty;
	const json &search = root.contains("search") && root["search"].is_object() ? root["search"] : empty;
	const json &proxy = root.contains("proxy") && root["proxy"].is_object() ? root["proxy"] : empty;
	settings.downloadSpeedLimit = std::max(speed.value("download", 0), 0);
	settings.uploadSpeedLimit = std::max(speed.value("upload", 0), 0);
	if (config.contains("theme") && config["theme"].is_number_integer())
		settings.theme = std::clamp(config["theme"].get<int>(), 0, maxThemeIndex);
	settings.downloadPath = root.value("download_path", "~/Downloads");
	settings.enableDht = root.value("enable_dht", true);
	settings.enableUpnp = root.value("enable_upnp", true);
	settings.enableNatPmp = root.value("enable_natpmp", true);
	settings.torznabEnabled = search.value("torznab_enabled", false);
	settings.torznabUrl = search.value("torznab_url", "");
	settings.proxyEnabled = proxy.value("enabled", false);
	settings.proxyType = proxy.value("type", "socks5");
	settings.proxyHost = proxy.value("host", "127.0.0.1");
	settings.proxyPort = std::clamp(proxy.value("port", 1080), 1, 65535);
	settings.proxyUsername = proxy.value("username", "");
	const json &ui = config.contains("ui") && config["ui"].is_object() ? config["ui"] : empty;
	settings.ui.sidebarWidth = std::clamp(ui.value("sidebar_width", 240), 120, 600);
	settings.ui.bottomPanelHeight = std::clamp(ui.value("bottom_panel_height", 300), 120, 1000);
	settings.ui.sidebarCollapsed = ui.value("sidebar_collapsed", false);
	settings.ui.selectedMainTab = std::max(ui.value("selected_main_tab", 0), 0);
	settings.ui.selectedDetailsTab = std::max(ui.value("selected_details_tab", 0), 0);
	settings.ui.detailsCollapsed = readBool(ui, "details_collapsed", false);
	settings.ui.sortField = boundedInt(ui, "sort_field", 0, 0, 100);
	settings.ui.sortAscending = readBool(ui, "sort_ascending", true);
	const json &connection = root.contains("connection") && root["connection"].is_object() ? root["connection"] : empty;
	const json &queue = root.contains("queue") && root["queue"].is_object() ? root["queue"] : empty;
	const EngineLimits defaults;
	settings.engine.listenPort = boundedInt(connection, "listen_port", defaults.listenPort, 1, 65535);
	settings.engine.maxConnections = boundedInt(connection, "max_connections", defaults.maxConnections, 2, 65535);
	settings.engine.maxActiveDownloads = boundedInt(queue, "max_active_downloads", defaults.maxActiveDownloads, 1, 1000);
	settings.engine.maxActiveSeeds = boundedInt(queue, "max_active_seeds", defaults.maxActiveSeeds, 1, 1000);
	settings.engine.seedRatioPercent = boundedInt(queue, "seed_ratio_percent", defaults.seedRatioPercent, 0, 1000000);
	if (root.contains("bandwidth") && root["bandwidth"].is_object())
		settings.bandwidth = bandwidthFromJson(root["bandwidth"]);
	if (root.contains("watched_folders"))
		settings.watchedFolders = watchedFoldersFromJson(root["watched_folders"]);
	return settings;
}

SaveHandle ConfigManager::savePreferencesCandidate(const std::string &path, const PreferencesSettings &settings)
{
	json candidate;
	{
		std::lock_guard<std::mutex> lock(configMutex);
		candidate = config;
	}
	applyPreferencesToJson(candidate, settings);
	return enqueueSave(path, std::move(candidate));
}

Result ConfigManager::commitPreferences(const PreferencesSettings &settings)
{
	std::lock_guard<std::mutex> lock(configMutex);
	applyPreferencesToJson(config, settings);
	return Result::Success();
}

SaveHandle ConfigManager::saveTorrents(std::vector<PersistedTorrent> torrents)
{
	// Resume data embeds the torrent metadata and can be large: the save worker
	// encodes it, so that the calling UI thread never waits.
	return enqueue({Utils::AppPaths::torrentsConfigPath().string(), {}, nullptr, std::move(torrents)});
}

Result ConfigManager::writeTorrentList(const std::string &path, const std::vector<PersistedTorrent> &torrents)
{
	std::string unreadableList;
	{
		std::lock_guard<std::mutex> lock(configMutex);
		unreadableList = pendingQuarantine;
	}
	if (!unreadableList.empty())
	{
		// Writing now would destroy the only copy of the previous list.
		const Result quarantine = quarantineTorrents(unreadableList);
		if (!quarantine)
			return Result::Failure("The torrent list is not saved, to preserve the previous one. " + quarantine.message,
				ResultCode::Storage, true);
	}

	json torrentsJson = json::array();
	std::unordered_map<std::string, std::string> previousResumeData;
	if (std::any_of(torrents.begin(), torrents.end(), [](const auto &torrent) { return torrent.resumeData.empty(); }))
	{
		std::lock_guard<std::mutex> lock(configMutex);
		if (config.contains("torrents") && config["torrents"].is_array())
		{
			for (const auto &entry : config["torrents"])
			{
				if (entry.is_object() && entry.value("magnet_uri", "").size() > 0 && entry.contains("resume_data") && entry["resume_data"].is_string())
					previousResumeData.emplace(entry["magnet_uri"].get<std::string>(), entry["resume_data"].get<std::string>());
			}
		}
	}
	for (const auto &torrent : torrents)
	{
		json torrentEntry = {
			{"magnet_uri", torrent.magnetUri},
			{"save_path", torrent.savePath}};

		if (!torrent.torrentFilePath.empty())
			torrentEntry["torrent_path"] = torrent.torrentFilePath;
		if (!torrent.resumeData.empty())
			torrentEntry["resume_data"] = encodeHex(torrent.resumeData);
		else if (auto previous = previousResumeData.find(torrent.magnetUri); previous != previousResumeData.end())
			torrentEntry["resume_data"] = previous->second;

		torrentsJson.push_back(std::move(torrentEntry));
	}
	json torrentsFile;
	{
		std::lock_guard<std::mutex> lock(configMutex);
		std::error_code error;
		if (path == lastWrittenTorrentsPath && config.contains("torrents") && config["torrents"] == torrentsJson
			&& std::filesystem::exists(path, error))
			return Result::Success();
		config["torrents"] = torrentsJson;
	}
	torrentsFile = {{"version", 2}};
	torrentsFile["torrents"] = std::move(torrentsJson);
	lastWrittenTorrentsPath.clear();
	std::string errorMessage;
	if (!writeJsonAtomically(path, torrentsFile, errorMessage))
		return Result::Failure(errorMessage, ResultCode::Storage, true);
	lastWrittenTorrentsPath = path;
	return Result::Success();
}

Result ConfigManager::loadTorrents(const std::string &path, std::vector<TorrentConfigData> &outTorrents)
{
	outTorrents.clear();

	json sourceConfig;
	bool fileFound = false;
	bool loadedFromFile = false;
	std::string loadError;
	std::vector<std::filesystem::path> candidates;
	if (!path.empty())
	{
		candidates.emplace_back(path);
		candidates.emplace_back(std::filesystem::path(path).string() + ".bak");
	}

	for (const auto &candidate : candidates)
	{
		std::ifstream file(candidate);
		if (!file.is_open())
			continue;
		fileFound = true;
		try
		{
			json candidateConfig;
			file >> candidateConfig;
			if (!candidateConfig.is_object())
			{
				loadError = "Invalid torrents configuration: root must be an object";
				continue;
			}
			// Older versions wrote null for an empty list. Rejecting it would
			// bring removed torrents back from the backup.
			if (candidateConfig.contains("torrents") && candidateConfig["torrents"].is_null())
				candidateConfig["torrents"] = json::array();
			if (candidateConfig.contains("torrents") && !candidateConfig["torrents"].is_array())
			{
				loadError = "Invalid torrents configuration: 'torrents' must be an array";
				continue;
			}

			sourceConfig = std::move(candidateConfig);
			loadedFromFile = true;
			if (candidate.extension() == ".bak")
				Utils::Logger::warning("config", "Loading backup torrents configuration: " + candidate.string());
			break;
		}
		catch (const json::parse_error &e)
		{
			loadError = "Failed to parse torrents configuration: " + std::string(e.what());
		}
		catch (const std::exception &e)
		{
			loadError = "Error loading torrents configuration: " + std::string(e.what());
		}
	}

	if (!loadedFromFile)
	{
		if (fileFound)
			return Result::Failure(loadError.empty() ? "Unable to load torrents configuration" : loadError);

		std::lock_guard<std::mutex> lock(configMutex);
		sourceConfig = config;
	}

	if (!sourceConfig.contains("torrents"))
		return Result::Success(); // No torrents to load is not an error

	try
	{
		const auto &torrentsJson = sourceConfig["torrents"];
		if (!torrentsJson.is_array())
		{
			return Result::Failure("Invalid torrents configuration: 'torrents' must be an array");
		}

		outTorrents.reserve(torrentsJson.size());
		for (const auto &torrent : torrentsJson)
		{
			if (!torrent.is_object())
			{
				Utils::Logger::warning("config", "Skipping a non-object torrent entry");
				continue;
			}
			TorrentConfigData data;
			if (torrent.contains("magnet_uri") && torrent["magnet_uri"].is_string())
				data.magnetUri = torrent["magnet_uri"];
			if (torrent.contains("save_path") && torrent["save_path"].is_string())
				data.savePath = torrent["save_path"];
			if (torrent.contains("torrent_path") && torrent["torrent_path"].is_string())
				data.torrentFilePath = torrent["torrent_path"];
			if (torrent.contains("resume_data") && torrent["resume_data"].is_string())
			{
				if (!decodeHex(torrent["resume_data"].get<std::string>(), data.resumeData))
					Utils::Logger::warning("config", "Ignoring invalid or oversized fast-resume data");
			}

			if (data.savePath.empty() || (data.magnetUri.empty() && data.torrentFilePath.empty() && data.resumeData.empty()))
			{
				Utils::Logger::warning("config", "Skipping an incomplete torrent entry");
				continue;
			}
			outTorrents.push_back(std::move(data));
		}
		return Result::Success();
	}
	catch (const std::exception &e)
	{
		outTorrents.clear();
		return Result::Failure("Error processing torrents: " + std::string(e.what()));
	}
}

Result ConfigManager::quarantineTorrents(const std::string &path)
{
	const auto suffix = ".corrupt-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
	std::string failures;
	for (const std::string &candidate : {path, path + ".bak"})
	{
		std::error_code error;
		if (!std::filesystem::exists(candidate, error))
			continue;
		std::filesystem::rename(candidate, candidate + suffix, error);
		if (error)
			failures += (failures.empty() ? "" : "; ") + candidate + ": " + error.message();
		else
			Utils::Logger::warning("config", "Unreadable torrent list kept as: " + candidate + suffix);
	}
	{
		// Until this succeeds, torrent saves retry it instead of writing.
		std::lock_guard<std::mutex> lock(configMutex);
		pendingQuarantine = failures.empty() ? std::string() : path;
	}
	if (!failures.empty())
		return Result::Failure("Unable to set aside the unreadable torrent list: " + failures, ResultCode::Storage);
	return Result::Success();
}

json ConfigManager::getConfig() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	return config;
}

void ConfigManager::ensureSettingsStructure()
{
	if (!config.contains("settings"))
	{
		config["settings"] = json::object();
	}
}

void ConfigManager::setDownloadSpeedLimit(int bytesPerSecond)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	if (!config["settings"].contains("speed_limits"))
	{
		config["settings"]["speed_limits"] = json::object();
	}
	config["settings"]["speed_limits"]["download"] = std::max(bytesPerSecond, 0);
}

void ConfigManager::setUploadSpeedLimit(int bytesPerSecond)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	if (!config["settings"].contains("speed_limits"))
	{
		config["settings"]["speed_limits"] = json::object();
	}
	config["settings"]["speed_limits"]["upload"] = std::max(bytesPerSecond, 0);
}

int ConfigManager::getDownloadSpeedLimit() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("speed_limits") && config["speed_limits"].contains("download"))
	{
		return config["speed_limits"]["download"];
	}
	if (config.contains("settings") && config["settings"].contains("speed_limits") &&
		config["settings"]["speed_limits"].contains("download"))
	{
		return config["settings"]["speed_limits"]["download"];
	}
	return 0; // 0 means unlimited
}

int ConfigManager::getUploadSpeedLimit() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("speed_limits") && config["speed_limits"].contains("upload"))
	{
		return config["speed_limits"]["upload"];
	}
	if (config.contains("settings") && config["settings"].contains("speed_limits") &&
		config["settings"]["speed_limits"].contains("upload"))
	{
		return config["settings"]["speed_limits"]["upload"];
	}
	return 0; // 0 means unlimited
}

void ConfigManager::setDownloadPath(const std::string &path)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["download_path"] = path;
}

std::string ConfigManager::getDownloadPath() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("settings") && config["settings"].contains("download_path"))
	{
		return config["settings"]["download_path"];
	}
	return "~/Downloads";
}

void ConfigManager::setEnableDHT(bool enable)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["enable_dht"] = enable;
}

bool ConfigManager::getEnableDHT() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("settings") && config["settings"].contains("enable_dht"))
	{
		return config["settings"]["enable_dht"];
	}
	return true; // Default to enabled
}

void ConfigManager::setEnableUPnP(bool enable)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["enable_upnp"] = enable;
}

bool ConfigManager::getEnableUPnP() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("settings") && config["settings"].contains("enable_upnp"))
	{
		return config["settings"]["enable_upnp"];
	}
	return true; // Default to enabled
}

void ConfigManager::setEnableNATPMP(bool enable)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["enable_natpmp"] = enable;
}

bool ConfigManager::getEnableNATPMP() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("settings") && config["settings"].contains("enable_natpmp"))
	{
		return config["settings"]["enable_natpmp"];
	}
	return true; // Default to enabled
}

void ConfigManager::setTorznabUrl(const std::string &url)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["search"]["torznab_url"] = url;
}

std::string ConfigManager::getTorznabUrl() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("settings") && config["settings"].contains("search"))
		return config["settings"]["search"].value("torznab_url", "");
	return {};
}

void ConfigManager::setTorznabEnabled(bool enable)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["search"]["torznab_enabled"] = enable;
}

bool ConfigManager::getTorznabEnabled() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("settings") && config["settings"].contains("search"))
		return config["settings"]["search"].value("torznab_enabled", false);
	return false;
}

void ConfigManager::setProxyEnabled(bool enable)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["proxy"]["enabled"] = enable;
}

bool ConfigManager::getProxyEnabled() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	return config.contains("settings") && config["settings"].contains("proxy")
		? config["settings"]["proxy"].value("enabled", false) : false;
}

void ConfigManager::setProxyType(const std::string &type)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["proxy"]["type"] = type == "http" ? "http" : "socks5";
}

std::string ConfigManager::getProxyType() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	return config.contains("settings") && config["settings"].contains("proxy")
		? config["settings"]["proxy"].value("type", "socks5") : "socks5";
}

void ConfigManager::setProxyHost(const std::string &host)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["proxy"]["host"] = host;
}

std::string ConfigManager::getProxyHost() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	return config.contains("settings") && config["settings"].contains("proxy")
		? config["settings"]["proxy"].value("host", "127.0.0.1") : "127.0.0.1";
}

void ConfigManager::setProxyPort(int port)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["proxy"]["port"] = std::clamp(port, 1, 65535);
}

int ConfigManager::getProxyPort() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (!config.contains("settings") || !config["settings"].contains("proxy"))
		return 1080;
	return std::clamp(config["settings"]["proxy"].value("port", 1080), 1, 65535);
}

void ConfigManager::setProxyUsername(const std::string &username)
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureSettingsStructure();
	config["settings"]["proxy"]["username"] = username;
}

std::string ConfigManager::getProxyUsername() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	return config.contains("settings") && config["settings"].contains("proxy")
		? config["settings"]["proxy"].value("username", "") : "";
}

int ConfigManager::getConfigVersion() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("version"))
	{
		return config["version"];
	}
	return 0; // Version 0 means unversioned/legacy config
}

void ConfigManager::ensureDefaultConfig()
{
	std::lock_guard<std::mutex> lock(configMutex);
	ensureDefaultConfigUnlocked();
}

void ConfigManager::ensureDefaultConfigUnlocked()
{
	json defaults = createDefaultConfig();

	// Ensure version is set
	if (!config.contains("version"))
	{
		config["version"] = CURRENT_CONFIG_VERSION;
	}

	// Ensure settings section exists
	if (!config.contains("settings") || !config["settings"].is_object())
	{
		config["settings"] = json::object();
	}

	// The generic repair below would silently disable a proxy whose state cannot
	// be read, and expose direct connections. Keep it enabled instead: with no
	// usable host, the application then stays offline.
	if (config["settings"].contains("proxy"))
	{
		auto &proxy = config["settings"]["proxy"];
		if (!proxy.is_object())
		{
			Utils::Logger::error("config", "The proxy settings are unreadable; network access stays disabled until they are fixed in Preferences");
			proxy = {{"enabled", true}, {"host", ""}};
		}
		else if (proxy.contains("enabled") && !proxy["enabled"].is_boolean())
		{
			Utils::Logger::error("config", "The proxy activation setting is unreadable; the proxy is treated as enabled");
			proxy["enabled"] = true;
		}
	}

	// Fill nested defaults without replacing valid user-owned values or unknown keys.
	applyMissingDefaults(config["settings"], defaults["settings"]);
	if (!config.contains("ui") || !config["ui"].is_object())
		config["ui"] = json::object();
	applyMissingDefaults(config["ui"], defaults["ui"]);
}

void ConfigManager::migrateConfig(int fromVersion, int toVersion)
{
	std::lock_guard<std::mutex> lock(configMutex);
	migrateConfigUnlocked(fromVersion, toVersion);
}

void ConfigManager::migrateConfigUnlocked(int fromVersion, int toVersion)
{
	std::cout << "Migrating config from version " << fromVersion << " to " << toVersion << std::endl;

	if (fromVersion == 0 && toVersion >= 1)
	{
		// Migration from unversioned to version 1
		// Wrap existing config in "settings" if not already wrapped
		if (!config.contains("settings"))
		{
			json oldConfig = config;
			config = createDefaultConfig();

			// Preserve old speed_limits if they exist
			if (oldConfig.contains("speed_limits"))
			{
				config["settings"]["speed_limits"] = oldConfig["speed_limits"];
			}

			// Preserve old download_path if it exists
			if (oldConfig.contains("download_path"))
			{
				config["settings"]["download_path"] = oldConfig["download_path"];
			}

			// Preserve old DHT/UPnP settings if they exist
			if (oldConfig.contains("enable_dht"))
			{
				config["settings"]["enable_dht"] = oldConfig["enable_dht"];
			}
			if (oldConfig.contains("enable_upnp"))
			{
				config["settings"]["enable_upnp"] = oldConfig["enable_upnp"];
			}
			if (oldConfig.contains("enable_natpmp"))
			{
				config["settings"]["enable_natpmp"] = oldConfig["enable_natpmp"];
			}

			// Preserve torrents list if it exists
			if (oldConfig.contains("torrents"))
			{
				config["torrents"] = oldConfig["torrents"];
			}
		}

		config["version"] = 1;
	}

	if (fromVersion <= 1 && toVersion >= 2)
	{
		if (!config.contains("ui") || !config["ui"].is_object())
			config["ui"] = json::object();
		config["version"] = 2;
	}

	// Version 3 only adds sections, which ensureDefaultConfigUnlocked() fills.
	if (fromVersion <= 2 && toVersion >= 3)
		config["version"] = 3;
}

void ConfigManager::saveFavoritesAndHistory(const std::vector<TorrentSearchResult> &favorites, const std::vector<std::string> &searchHistory)
{
	// Save favorites
	json favoritesJson = json::array();
	for (const auto &fav : favorites)
	{
		json favEntry = {
			{"name", fav.name},
			{"magnet_uri", fav.magnetUri},
			{"info_hash", fav.infoHash},
			{"size_bytes", fav.sizeBytes},
			{"seeders", fav.seeders},
			{"leechers", fav.leechers},
			{"date_uploaded", fav.dateUploaded},
			{"category", fav.category},
			{"created_unix", fav.createdUnix},
			{"scraped_date", fav.scrapedDate},
			{"completed", fav.completed}};
		favoritesJson.push_back(favEntry);
	}
	json configSnapshot;
	{
		std::lock_guard<std::mutex> lock(configMutex);
		config["favorites"] = std::move(favoritesJson);

		// Save search history
		config["search_history"] = searchHistory;

		// Ensure version is always present before saving
		if (!config.contains("version"))
		{
			config["version"] = CURRENT_CONFIG_VERSION;
		}
		configSnapshot = config;
	}

	// Save to file
	enqueueSave(Utils::AppPaths::settingsConfigPath().string(), std::move(configSnapshot));
}

void ConfigManager::loadFavoritesAndHistory(std::vector<TorrentSearchResult> &favorites, std::vector<std::string> &searchHistory)
{
	favorites.clear();
	searchHistory.clear();

	json configSnapshot;
	{
		std::lock_guard<std::mutex> lock(configMutex);
		configSnapshot = config;
	}

	// Load favorites
	if (configSnapshot.contains("favorites") && configSnapshot["favorites"].is_array())
	{
		for (const auto &favJson : configSnapshot["favorites"])
		{
			if (!favJson.is_object())
			{
				Utils::Logger::warning("config", "Skipping a non-object favorite entry");
				continue;
			}
			TorrentSearchResult fav;
			readField(favJson, "name", fav.name);
			readField(favJson, "magnet_uri", fav.magnetUri);
			readField(favJson, "info_hash", fav.infoHash);
			readField(favJson, "size_bytes", fav.sizeBytes);
			readField(favJson, "seeders", fav.seeders);
			readField(favJson, "leechers", fav.leechers);
			readField(favJson, "date_uploaded", fav.dateUploaded);
			readField(favJson, "category", fav.category);
			readField(favJson, "created_unix", fav.createdUnix);
			readField(favJson, "scraped_date", fav.scrapedDate);
			readField(favJson, "completed", fav.completed);
			if (fav.name.empty() && fav.magnetUri.empty() && fav.infoHash.empty())
			{
				Utils::Logger::warning("config", "Skipping an unusable favorite entry");
				continue;
			}
			favorites.push_back(fav);
		}
	}

	// Load search history
	if (configSnapshot.contains("search_history") && configSnapshot["search_history"].is_array())
	{
		for (const auto &historyItem : configSnapshot["search_history"])
		{
			if (historyItem.is_string())
			{
				searchHistory.push_back(historyItem);
			}
		}
	}
}

void ConfigManager::setTheme(int themeIndex)
{
	std::lock_guard<std::mutex> lock(configMutex);
	config["theme"] = std::clamp(themeIndex, 0, maxThemeIndex);
}

int ConfigManager::getTheme() const
{
	std::lock_guard<std::mutex> lock(configMutex);
	if (config.contains("theme"))
	{
		// Handle both string (legacy) and number formats
		if (config["theme"].is_string())
		{
			std::string themeStr = config["theme"];
			if (themeStr == "dark")
				return 0;
			if (themeStr == "ocean")
				return 1;
			if (themeStr == "nord")
				return 2;
			if (themeStr == "dracula")
				return 3;
			if (themeStr == "cyberpunk")
				return 4;
			if (themeStr == "system")
				return 5;
			if (themeStr == "light")
				return 6;
			if (themeStr == "high-contrast" || themeStr == "high_contrast")
				return 7;
			return 0; // Default to dark if unknown
		}
		else if (config["theme"].is_number_integer())
		{
			return std::clamp(config["theme"].get<int>(), 0, maxThemeIndex);
		}
	}
	return 0; // Default to Dark theme
}

void ConfigManager::waitForAsyncOperations()
{
	std::unique_lock<std::mutex> lock(queueMutex);
	queueCv.wait(lock, [this] { return activeJobs == 0 && saveQueue.empty(); });
}

void ConfigManager::applyDefaultConfig()
{
	std::lock_guard<std::mutex> lock(configMutex);

	// Use platform-appropriate default download path
	// Note: This is just a fallback default. The actual download path
	// is typically managed by the application preferences controller.
	std::string default_path;
#ifdef _WIN32
	const char* user_profile = std::getenv("USERPROFILE");
	// Validate that the environment variable was retrieved successfully and is non-empty
	if (user_profile && user_profile[0] != '\0') {
		default_path = std::string(user_profile) + "\\Downloads";
	} else {
		// Safe fallback that should exist on all Windows systems
		default_path = "C:\\Users\\Public\\Downloads";
	}
#else
	const char* home_dir = std::getenv("HOME");
	// Validate that the environment variable was retrieved successfully and is non-empty
	if (home_dir && home_dir[0] != '\0') {
		default_path = std::string(home_dir) + "/Downloads";
	} else {
		// Use XDG_DOWNLOAD_DIR standard location as fallback
		default_path = "/var/tmp";
	}
#endif

	json defaultConfig = createDefaultConfig();
	// Update the download path in the default config with the platform-appropriate path
	defaultConfig["settings"]["download_path"] = default_path;
	config = defaultConfig;
}

bool ConfigManager::validateConfig()
{
	// If config is empty or not an object, it's invalid
	if (config.is_null() || !config.is_object())
	{
		return false;
	}

	// Validate speed_limits if present (check both old and new structure)
	if (config.contains("speed_limits"))
	{
		const auto &speedLimits = config["speed_limits"];
		if (!speedLimits.is_object())
		{
			return false;
		}

		// Check download limit is a valid number if present
		if (speedLimits.contains("download"))
		{
			if (!speedLimits["download"].is_number_integer())
			{
				return false;
			}
			int downloadLimit = speedLimits["download"];
			if (downloadLimit < 0)
			{
				return false;
			}
		}

		// Check upload limit is a valid number if present
		if (speedLimits.contains("upload"))
		{
			if (!speedLimits["upload"].is_number_integer())
			{
				return false;
			}
			int uploadLimit = speedLimits["upload"];
			if (uploadLimit < 0)
			{
				return false;
			}
		}
	}

	// Validate settings.speed_limits if present (new structure)
	if (config.contains("settings") && config["settings"].is_object())
	{
		const auto &settings = config["settings"];
		if (settings.contains("speed_limits") && settings["speed_limits"].is_object())
		{
			const auto &speedLimits = settings["speed_limits"];
			
			if (speedLimits.contains("download"))
			{
				if (!speedLimits["download"].is_number_integer())
				{
					return false;
				}
				int downloadLimit = speedLimits["download"];
				if (downloadLimit < 0)
				{
					return false;
				}
			}

			if (speedLimits.contains("upload"))
			{
				if (!speedLimits["upload"].is_number_integer())
				{
					return false;
				}
				int uploadLimit = speedLimits["upload"];
				if (uploadLimit < 0)
				{
					return false;
				}
			}
		}
	}

	if (config.contains("ui"))
	{
		const auto &ui = config["ui"];
		if (!ui.is_object())
			return false;
		if (ui.contains("sidebar_width") &&
			(!ui["sidebar_width"].is_number_integer() || ui["sidebar_width"].get<int>() < 120 || ui["sidebar_width"].get<int>() > 600))
			return false;
		if (ui.contains("bottom_panel_height") &&
			(!ui["bottom_panel_height"].is_number_integer() || ui["bottom_panel_height"].get<int>() < 120 || ui["bottom_panel_height"].get<int>() > 1000))
			return false;
		if (ui.contains("sidebar_collapsed") && !ui["sidebar_collapsed"].is_boolean())
			return false;
		if (ui.contains("selected_main_tab") &&
			(!ui["selected_main_tab"].is_number_integer() || ui["selected_main_tab"].get<int>() < 0))
			return false;
		if (ui.contains("selected_details_tab") &&
			(!ui["selected_details_tab"].is_number_integer() || ui["selected_details_tab"].get<int>() < 0))
			return false;
	}

	return true;
}
