#pragma once

#include "AutomationSettings.hpp"
#include "Result.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct WatchedFolderEvent
{
	enum class Kind
	{
		Imported,
		Duplicate,
		Failed
	};

	Kind kind = Kind::Imported;
	// The .torrent file, or the folder when the folder itself is the problem.
	std::string path;
	// Plain English, shown to users.
	std::string message;
};

// Declared outside the service because a nested type with member initializers
// cannot be used as a default argument of its enclosing class.
struct WatchedFolderOptions
{
	std::chrono::milliseconds pollInterval{2000};
	// How long the size and the modification time must stay the same.
	std::chrono::milliseconds stableFor{1500};
	std::size_t maxFileSize = 32 * 1024 * 1024;
	// Levels of subdirectories visited by a recursive folder.
	std::size_t maxDepth = 8;
	// Remembers the files that were added and left in place, so that a torrent
	// removed by the user does not come back at the next start. Empty disables it.
	std::filesystem::path historyFile;
};

// Adds the .torrent files that appear in the configured folders.
//
// The folders are polled at a low frequency from one worker thread. Native
// change notifications are not delivered for most network shares, which are a
// common place for a watched folder, and polling behaves the same everywhere.
class WatchedFolderService
{
public:
	// Called on the worker thread. A failure with ResultCode::Duplicate means the
	// torrent is already in the client.
	using Importer = std::function<Result(const std::string &torrentPath, const std::string &downloadPath, bool startPaused)>;
	// Called on the worker thread after some imports. Until it succeeds, the files
	// are neither moved, deleted, nor remembered: they may be the only copy.
	using Saver = std::function<Result()>;
	using Options = WatchedFolderOptions;

	static constexpr std::size_t maxFolders = 32;
	static constexpr std::size_t maxPendingEvents = 200;

	explicit WatchedFolderService(Importer importer, Saver saver = {}, Options options = {});
	~WatchedFolderService();

	WatchedFolderService(const WatchedFolderService &) = delete;
	WatchedFolderService &operator=(const WatchedFolderService &) = delete;

	static Result validate(const std::vector<WatchedFolder> &folders);

	// Thread-safe and does not wait for an import in progress. Files that were
	// already handled stay handled as long as their folder remains in the list,
	// even disabled. A relative archivePath is relative to the watched folder.
	void configure(std::vector<WatchedFolder> folders);

	// Waits for the import in progress, if any. Final: later calls to configure()
	// are ignored, so a late settings change cannot restart the worker at shutdown.
	void stop();

	std::vector<WatchedFolderEvent> drainEvents();

private:
	struct FileVersion
	{
		std::uintmax_t size = 0;
		std::filesystem::file_time_type modified;

		bool operator==(const FileVersion &) const = default;
	};

	struct FileState
	{
		FileVersion version;
		std::chrono::steady_clock::time_point stableSince;
		std::uint64_t lastScan = 0;
		bool handled = false;
		// Added, left in place, and written to the history.
		bool remembered = false;
		bool unreadableReported = false;
	};

	struct AcceptedFile
	{
		std::filesystem::path path;
		bool duplicate = false;
	};

	struct FolderState
	{
		WatchedFolder settings;
		std::filesystem::path root;
		std::filesystem::path archive;
		std::map<std::filesystem::path, FileState> files;
		bool unavailableReported = false;
	};

	static bool readVersion(const std::filesystem::path &path, FileVersion &version);

	void run();
	void applyFolders(const std::vector<WatchedFolder> &folders);
	void scan(FolderState &folder);
	// Returns false when the scan was interrupted or the folder is unavailable.
	bool collectFiles(FolderState &folder);
	// Returns the file when the client has the torrent.
	std::optional<AcceptedFile> importFile(const FolderState &folder, const std::filesystem::path &path, FileState &file);
	void finishFiles(FolderState &folder, const std::vector<AcceptedFile> &accepted);
	void loadHistory();
	void saveHistory();
	void finishFile(const FolderState &folder, const std::filesystem::path &path, const FileState &file, bool duplicate);
	void reportUnavailable(FolderState &folder, const std::string &reason);
	bool isArchive(const FolderState &folder, const std::filesystem::path &directory) const;
	bool interrupted();
	void addEvent(WatchedFolderEvent::Kind kind, const std::filesystem::path &path, const std::string &message);

	const Importer importer_;
	const Saver saver_;
	const Options options_;

	std::mutex mutex_;
	std::condition_variable changed_;
	// Guarded by mutex_.
	std::vector<WatchedFolder> folders_;
	std::uint64_t generation_ = 0;
	bool stopping_ = false;
	bool running_ = false;
	std::thread worker_;

	std::mutex eventsMutex_;
	std::deque<WatchedFolderEvent> events_;

	// Only used by the worker. Kept here so that it survives a pause during which
	// every folder is disabled and no thread runs.
	std::vector<FolderState> states_;
	// Files of an earlier run that no scan has met yet.
	std::map<std::filesystem::path, FileVersion> history_;
	bool historyLoaded_ = false;
	std::uint64_t appliedGeneration_ = 0;
	std::uint64_t scanNumber_ = 0;
};
