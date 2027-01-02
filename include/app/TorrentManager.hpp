#pragma once

#include "Result.hpp"
#include <libtorrent/session.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/info_hash.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cstdint>
#include <chrono>
#include <mutex>
#include <memory>
#include <optional>
#include <atomic>
#include <condition_variable>
#include <thread>
#include <deque>
#include <array>

#include "AutomationSettings.hpp"
#include "PersistedTorrent.hpp"
#include "Logger.hpp"
#include <future>

struct TorrentConfigData;

enum class TorrentEventType
{
	Log,
	ResumeData,
	ResumeFailed,
	StatusChanged,
	Finished,
	StorageMoved,
	StorageMoveFailed,
	RatioReached
};

struct TorrentEvent
{
	TorrentEventType type = TorrentEventType::Log;
	Utils::LogLevel severity = Utils::LogLevel::Info;
	std::string category;
	std::string message;
	std::optional<lt::info_hash_t> hash;
};

// A value snapshot used by the UI and persistence layers. The map containing
// these entries never escapes TorrentManager, so callers cannot race a map
// mutation while rendering or saving the application state.
struct ManagedTorrent
{
	lt::info_hash_t hash;
	lt::torrent_handle handle;
	std::string torrentFilePath;
	std::vector<char> resumeData;
	std::string displayName;
};

struct PersistenceSnapshotResult
{
	bool success = false;
	std::vector<PersistedTorrent> torrents;
	std::string errorMessage;
};

struct TorrentOperationFailure
{
	lt::info_hash_t hash;
	std::string message;
};

struct TorrentBatchResult
{
	std::size_t requested = 0;
	std::size_t succeeded = 0;
	std::vector<TorrentOperationFailure> failures;

	bool success() const { return failures.empty(); }
};

enum class TorrentRemovalMode
{
	KeepAllFiles,
	DeleteData,
	DeleteSourceTorrent,
	DeleteDataAndSourceTorrent
};

enum class TorrentCommand
{
	Pause,
	Resume,
	ForceStart,
	ForceRecheck,
	MoveQueueUp,
	MoveQueueDown,
	ForceReannounce,
	EnableSequential,
	DisableSequential
};

enum class TorrentDetailSection
{
	Files = 0,
	Peers = 1,
	Trackers = 2,
	Overview = 3
};

struct TorrentAddOptions
{
	bool startPaused = false;
	bool sequential = false;
};

// What a .torrent file contains, read without adding it.
struct TorrentFileSummary
{
	std::string name;
	std::int64_t totalSize = 0;
	int fileCount = 0;
};

struct SessionStats
{
	bool listening = false;
	// A peer reached this client, so its port is open from the outside.
	bool hasIncomingConnections = false;
	std::int64_t dhtNodes = 0;
};

enum class TorrentDetailState
{
	Loading,
	Ready,
	Unavailable,
	Failed
};

struct TorrentFileSnapshot
{
	int index = -1;
	std::string name;
	std::string relativePath;
	std::int64_t size = 0;
	std::int64_t downloaded = 0;
	int priority = 0;
};

struct TorrentPeerSnapshot
{
	std::string address;
	std::string client;
	std::string flags;
	int downloadSpeed = 0;
	int uploadSpeed = 0;
	float progress = 0.0f;
};

enum class TorrentTrackerState
{
	NotContacted,
	Updating,
	Working,
	Failed
};

struct TorrentTrackerSnapshot
{
	std::string url;
	bool verified = false;
	TorrentTrackerState state = TorrentTrackerState::NotContacted;
	// The tracker's own message, or the last error.
	std::string message;
	int tier = 0;
	// -1 when the tracker did not report it.
	int seeds = -1;
	int peers = -1;
	std::int64_t nextAnnounceSeconds = -1;
};

struct TorrentOverviewSnapshot
{
	// Completed share of consecutive piece ranges, from 0 to 255. Empty until the
	// metadata is known.
	std::vector<std::uint8_t> pieceMap;
	int pieceCount = 0;
	int completedPieces = 0;
	int pieceLength = 0;
	float availability = -1.0f;
	std::int64_t addedTime = 0;
	std::int64_t completedTime = 0;
	std::int64_t activeSeconds = 0;
	std::string comment;
	bool isPrivate = false;
};

struct TorrentDetailsSnapshot
{
	TorrentDetailSection section = TorrentDetailSection::Files;
	TorrentDetailState state = TorrentDetailState::Loading;
	std::string savePath;
	std::string message;
	bool truncated = false;
	std::uint64_t revision = 0;
	std::vector<TorrentFileSnapshot> files;
	std::vector<TorrentPeerSnapshot> peers;
	std::vector<TorrentTrackerSnapshot> trackers;
	TorrentOverviewSnapshot overview;
};

class TorrentManager
{
public:
	enum class NetworkStart
	{
		Immediate,
		// No torrent traffic, DHT or local discovery until startNetwork(), so a
		// proxy can be configured before anything leaves the machine.
		Deferred
	};

	explicit TorrentManager(NetworkStart networkStart = NetworkStart::Immediate);
	~TorrentManager();
	TorrentManager(const TorrentManager &) = delete;
	TorrentManager &operator=(const TorrentManager &) = delete;
	Result addTorrent(const std::string &torrentPath, const std::string &savePath = "./downloads",
		TorrentAddOptions options = {});
	Result addMagnetTorrent(const std::string &magnetUri, const std::string &savePath = "./downloads",
		TorrentAddOptions options = {});
	// Reads the file: call it from a worker thread.
	static Result inspectTorrentFile(const std::string &torrentPath, TorrentFileSummary &summary);
	void addTorrentsFromConfig(const std::vector<TorrentConfigData> &torrents);
	Result removeTorrent(const lt::info_hash_t &hash, TorrentRemovalMode removeMode);
	Result executeCommand(const lt::info_hash_t &hash, TorrentCommand command);
	TorrentBatchResult removeTorrents(const std::vector<lt::info_hash_t> &hashes, TorrentRemovalMode removeMode);
	TorrentBatchResult executeCommand(const std::vector<lt::info_hash_t> &hashes, TorrentCommand command);
	std::vector<ManagedTorrent> getTorrentSnapshot() const;
	std::uint64_t getTorrentCollectionRevision() const { return torrentCollectionRevision.load(); }
	// With reuseUnchanged, torrents that did not change since the last snapshot
	// keep the resume data collected then.
	Result getPersistenceSnapshot(std::vector<ManagedTorrent> &snapshot,
		std::chrono::milliseconds timeout = std::chrono::seconds(5), bool reuseUnchanged = false);
	PersistedTorrent toPersistedTorrent(const ManagedTorrent &torrent) const;
	// Also includes saved torrents that could not be restored in this session.
	std::vector<PersistedTorrent> toPersistedTorrents(const std::vector<ManagedTorrent> &torrents) const;

	// Speed limit methods
	void setDownloadSpeedLimit(int bytesPerSecond); // 0 means unlimited
	void setUploadSpeedLimit(int bytesPerSecond);	// 0 means unlimited
	int getDownloadSpeedLimit() const;
	int getUploadSpeedLimit() const;
	void configureDiscovery(bool enableDht, bool enableUpnp, bool enableNatPmp);
	// The listen port takes effect at once when the network runs, and otherwise
	// when it starts.
	void configureEngine(const EngineLimits &limits);
	void startNetwork();
	bool isNetworkActive() const;
	// Updated about once per second by the status worker.
	SessionStats getSessionStats() const;
	// Uploaded data over downloaded data.
	static double shareRatio(const lt::torrent_status &status);

	// Status cache methods
	std::optional<lt::torrent_status> getCachedStatus(const lt::info_hash_t &hash) const;
	std::shared_ptr<const std::unordered_map<lt::info_hash_t, lt::torrent_status>> getStatusCache() const;
	std::uint64_t getStatusRevision() const;
	void refreshStatusCache();
	void requestStatusRefresh();
	void setCacheRefreshInterval(int milliseconds);
	bool shouldRefreshCache() const;

	// Asynchronous, UI-safe snapshots for potentially expensive detail views.
	void requestDetailsRefresh(const lt::info_hash_t &hash, TorrentDetailSection section);
	std::shared_ptr<const TorrentDetailsSnapshot> getDetailsSnapshot(const lt::info_hash_t &hash, TorrentDetailSection section) const;
	Result setFilePriority(const lt::info_hash_t &hash, int fileIndex, int priority);
	Result setAllFilePriorities(const lt::info_hash_t &hash, int priority);
	Result addTracker(const lt::info_hash_t &hash, const std::string &url);
	Result removeTracker(const lt::info_hash_t &hash, const std::string &url);
	// Moves the data in the background. The outcome is reported as an event.
	// Existing files at the destination are never replaced.
	Result moveStorage(const lt::info_hash_t &hash, const std::string &destination);

	// Sequential download (streaming) methods
	void setSequentialDownload(const lt::info_hash_t &hash, bool sequential);
	bool isSequentialDownload(const lt::info_hash_t &hash) const;

	// Proxy configuration methods
	// proxyType: 0 disables the proxy, 1 selects SOCKS5, 2 selects HTTP.
	void setProxyConfig(const std::string &hostname, int port, const std::string &username = "", const std::string &password = "", int proxyType = 0);

	// Asynchronous persistence snapshot methods
	Result requestPersistenceSnapshot();
	std::optional<PersistenceSnapshotResult> pollPersistenceSnapshot();

	// Event draining methods (replaces raw pollAlerts)
	std::vector<TorrentEvent> drainEvents();

private:
	lt::session session;
	mutable std::mutex operationMutex;
	mutable std::mutex stateMutex;
	std::unordered_map<lt::info_hash_t, lt::torrent_handle> torrents;
	std::unordered_map<lt::info_hash_t, std::string> torrentFilePaths;
	std::unordered_map<lt::info_hash_t, std::string> torrentDisplayNames;
	std::atomic<std::uint64_t> torrentCollectionRevision{0};
	Result findHandle(const lt::info_hash_t &hash, lt::torrent_handle &handle) const;

	mutable std::mutex engineMutex;
	EngineLimits engineLimits; // Protected by engineMutex.
	bool networkStarted = false; // Protected by engineMutex.
	// Torrents already stopped at the ratio limit: resuming one is the user's
	// decision to go on. Used under operationMutex.
	std::unordered_set<lt::info_hash_t> ratioStopped;
	void enforceSeedRatio(const std::unordered_map<lt::info_hash_t, lt::torrent_status> &statuses);
	std::atomic<std::int64_t> dhtNodes{0};
	std::atomic<bool> incomingConnections{false};
	std::atomic<bool> listening{false};
	// Used under operationMutex.
	std::chrono::steady_clock::time_point lastStatsRequest;
	// Torrents seen downloading, to tell a completion from a restored seed.
	// Protected by cacheMutex.
	std::unordered_set<lt::info_hash_t> downloadingTorrents;
	// Requires alertMutex_.
	void pushEventLocked(TorrentEvent event);
	void refreshDetailsNow(const lt::info_hash_t &hash, TorrentDetailSection section);
	// Shows a requested priority before the worker reads it back.
	void showFilePriority(const lt::info_hash_t &hash, std::optional<int> fileIndex, int priority);

	// Saved torrents that could not be restored in this session, for example
	// because their drive is missing. Protected by stateMutex.
	struct UnrestoredTorrent
	{
		lt::info_hash_t identity;
		PersistedTorrent torrent;
	};
	std::vector<UnrestoredTorrent> unrestoredTorrents;
	void keepUnrestoredTorrent(PersistedTorrent torrent, const std::string &reason);
	void forgetUnrestoredTorrentLocked(const lt::info_hash_t &hash);

	// Alert pump & persistence synchronization
	mutable std::mutex alertMutex_;
	std::condition_variable alertCv_;
	std::atomic<bool> stopAlertWorker_{false};
	std::deque<TorrentEvent> eventsQueue_;
	// Latest resume data of each torrent. The handle tells a torrent that was
	// removed and added again from the one the data belongs to.
	struct StoredResumeData
	{
		lt::torrent_handle handle;
		std::vector<char> data;
	};
	std::unordered_map<lt::info_hash_t, StoredResumeData> resumeDataStore_;
	std::unordered_set<lt::info_hash_t> pendingResumeHashes_;
	std::thread alertWorker_;
	void alertWorkerLoop();
	lt::info_hash_t managedHash(const lt::torrent_handle &handle) const;

	// Async persistence task
	mutable std::mutex asyncPersistenceMutex_;
	std::future<PersistenceSnapshotResult> asyncPersistenceFuture_;
	bool asyncPersistencePending_{false};
	std::atomic<bool> shuttingDown_{false};

	// Status cache
	mutable std::mutex cacheMutex;
	std::shared_ptr<const std::unordered_map<lt::info_hash_t, lt::torrent_status>> statusCache = std::make_shared<std::unordered_map<lt::info_hash_t, lt::torrent_status>>();
	std::uint64_t statusRevision = 0;
	std::chrono::steady_clock::time_point lastCacheRefresh;
	int cacheRefreshIntervalMs = 250; // Default 250ms
	std::mutex statusWorkerMutex;
	std::condition_variable statusWorkerCv;
	std::atomic<bool> stopStatusWorker{false};
	std::atomic<bool> statusRefreshPending{false};
	std::thread statusWorker;
	void statusWorkerLoop();

	struct DetailRequest
	{
		lt::info_hash_t hash;
		TorrentDetailSection section;
	};
	mutable std::mutex detailMutex;
	std::condition_variable detailCv;
	std::deque<DetailRequest> detailRequests;
	static constexpr std::size_t detailSectionCount = 4;
	std::array<std::unordered_set<lt::info_hash_t>, detailSectionCount> pendingDetailRequests;
	std::array<std::unordered_map<lt::info_hash_t, std::shared_ptr<const TorrentDetailsSnapshot>>, detailSectionCount> detailCache;
	std::array<std::unordered_map<lt::info_hash_t, std::uint64_t>, detailSectionCount> detailRevisions;
	std::array<std::unordered_map<lt::info_hash_t, std::chrono::steady_clock::time_point>, detailSectionCount> detailLastRefresh;
	std::atomic<bool> stopDetailWorker{false};
	std::thread detailWorker;
	void detailWorkerLoop();
	std::shared_ptr<TorrentDetailsSnapshot> collectDetails(const DetailRequest &request);
};
