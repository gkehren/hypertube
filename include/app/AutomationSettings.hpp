#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Persisted settings of the engine and of the background services. They are plain
// values: the services own their behavior and the configuration their storage.

// Session-wide limits. The defaults are the ones of libtorrent.
struct EngineLimits
{
	int listenPort = 6881;
	int maxConnections = 200;
	int maxActiveDownloads = 3;
	int maxActiveSeeds = 5;
	// Seeding stops once this share ratio is reached, in percent. 0 never stops.
	int seedRatioPercent = 0;

	bool operator==(const EngineLimits &) const = default;
};

struct BandwidthProfile
{
	std::string id;
	std::string name;
	// Bytes per second, 0 means unlimited.
	int downloadLimit = 0;
	int uploadLimit = 0;

	bool operator==(const BandwidthProfile &) const = default;
};

// Selects a profile on some days of the week, in local time.
struct BandwidthRule
{
	static constexpr int minutesPerDay = 24 * 60;

	// Bit 0 is Monday and bit 6 is Sunday.
	std::uint8_t days = 0x7f;
	// Minutes since midnight. An end that is not after the start belongs to the
	// next day, so equal values cover 24 hours.
	int startMinute = 0;
	int endMinute = 0;
	std::string profileId;
	bool enabled = true;

	bool operator==(const BandwidthRule &) const = default;
};

struct BandwidthPlan
{
	bool scheduleEnabled = false;
	std::vector<BandwidthProfile> profiles;
	// The first matching rule wins.
	std::vector<BandwidthRule> rules;

	bool operator==(const BandwidthPlan &) const = default;
};

enum class WatchedFolderAction
{
	Keep = 0,
	Archive = 1,
	Delete = 2
};

struct WatchedFolder
{
	std::string path;
	// Destination of the downloaded data. Empty means the default directory.
	std::string downloadPath;
	// What happens to the .torrent file once the torrent has been accepted.
	WatchedFolderAction action = WatchedFolderAction::Keep;
	// Used by Archive. Empty means an "imported" directory inside path.
	std::string archivePath;
	bool enabled = true;
	bool recursive = false;
	bool startPaused = false;

	bool operator==(const WatchedFolder &) const = default;
};
