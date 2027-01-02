#include "WatchedFolderService.hpp"

#include "AppPaths.hpp"
#include "FileUtils.hpp"
#include "Logger.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace
{
constexpr const char *logCategory = "watch";
constexpr int maxArchiveNames = 10000;

bool isBlank(const std::string &value)
{
	return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

bool isEnabled(const WatchedFolder &folder)
{
	return folder.enabled && !isBlank(folder.path);
}

// The same folder always gives the same path, with or without a final separator.
fs::path normalized(const fs::path &path)
{
	const fs::path normal = path.lexically_normal();
	return normal.has_filename() || !normal.has_relative_path() ? normal : normal.parent_path();
}

fs::path rootDirectory(const WatchedFolder &folder)
{
	return normalized(Utils::AppPaths::expandUserPath(folder.path));
}

fs::path archiveDirectory(const WatchedFolder &folder, const fs::path &root)
{
	if (isBlank(folder.archivePath))
		return root / "imported";
	return normalized(root / Utils::AppPaths::expandUserPath(folder.archivePath));
}

bool isSameDirectory(const fs::path &left, const fs::path &right)
{
	if (left == right)
		return true;
	// Also covers links and file systems that ignore case.
	std::error_code error;
	return fs::equivalent(left, right, error) && !error;
}

bool isInside(const fs::path &path, const fs::path &directory)
{
	return std::mismatch(directory.begin(), directory.end(), path.begin(), path.end()).first == directory.end();
}

bool isHidden(const fs::path &path)
{
	const fs::path name = path.filename();
	if (!name.empty() && name.native().front() == '.')
		return true;
#ifdef _WIN32
	const DWORD attributes = GetFileAttributesW(path.c_str());
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
#else
	return false;
#endif
}

// Works on native characters because converting a name can throw on Windows.
bool hasTorrentExtension(const fs::path &path)
{
	constexpr std::string_view expected = ".torrent";
	const fs::path extension = path.extension();
	const auto &actual = extension.native();
	return std::equal(actual.begin(), actual.end(), expected.begin(), expected.end(), [](auto character, char lower)
	{
		return character == lower || (character >= 'A' && character <= 'Z' && character - 'A' + 'a' == lower);
	});
}

std::string quoted(const fs::path &path)
{
	return "'" + path.string() + "'";
}

bool hasSameContent(const fs::path &left, const fs::path &right)
{
	std::ifstream first(left, std::ios::binary);
	std::ifstream second(right, std::ios::binary);
	if (!first || !second)
		return false;
	std::array<char, 16 * 1024> firstBlock;
	std::array<char, 16 * 1024> secondBlock;
	while (true)
	{
		first.read(firstBlock.data(), static_cast<std::streamsize>(firstBlock.size()));
		second.read(secondBlock.data(), static_cast<std::streamsize>(secondBlock.size()));
		if (first.bad() || second.bad() || first.gcount() != second.gcount() ||
			!std::equal(firstBlock.begin(), firstBlock.begin() + first.gcount(), secondBlock.begin()))
			return false;
		if (first.eof() || second.eof())
			return first.eof() && second.eof();
	}
}

// Creates target with the content of source, and never replaces a file. A rename
// would silently overwrite a file created at the same moment; a hard link fails.
// File systems without hard links and other volumes get a verified copy.
std::error_code duplicateFile(const fs::path &source, const fs::path &target)
{
	std::error_code error;
	if (fs::symlink_status(target, error).type() != fs::file_type::not_found)
		return error ? error : std::make_error_code(std::errc::file_exists);

	error.clear();
	fs::create_hard_link(source, target, error);
	if (!error || error == std::errc::file_exists)
		return error;

	error.clear();
	fs::copy_file(source, target, fs::copy_options::none, error);
	if (error == std::errc::file_exists)
		return error;
	if (!error)
	{
		// Best effort: some network shares do not support it.
		Utils::FileUtils::FileOperations().flushToDisk(target);
		if (!hasSameContent(source, target))
			error = std::make_error_code(std::errc::io_error);
	}
	if (error)
	{
		std::error_code ignored;
		fs::remove(target, ignored);
	}
	return error;
}

std::error_code moveToDirectory(const fs::path &source, const fs::path &directory)
{
	std::error_code error;
	fs::create_directories(directory, error);
	if (error)
		return error;

	for (int number = 0; number < maxArchiveNames; ++number)
	{
		fs::path name = source.filename();
		if (number > 0)
		{
			name = source.stem();
			name += " (" + std::to_string(number) + ")";
			name += source.extension();
		}
		const fs::path target = directory / name;
		error = duplicateFile(source, target);
		if (error == std::errc::file_exists)
			continue;
		if (error)
			return error;

		fs::remove(source, error);
		if (error)
		{
			std::error_code ignored;
			fs::remove(target, ignored);
		}
		return error;
	}
	return std::make_error_code(std::errc::file_exists);
}
} // namespace

WatchedFolderService::WatchedFolderService(Importer importer, Saver saver, Options options)
	: importer_(std::move(importer)), saver_(std::move(saver)), options_(std::move(options))
{
}

WatchedFolderService::~WatchedFolderService()
{
	stop();
}

Result WatchedFolderService::validate(const std::vector<WatchedFolder> &folders)
{
	if (folders.size() > maxFolders)
		return Result::Failure("You can watch at most " + std::to_string(maxFolders) + " folders.", ResultCode::InvalidInput);

	try
	{
		std::vector<fs::path> roots;
		for (const auto &folder : folders)
		{
			if (isBlank(folder.path))
				return Result::Failure("Choose a folder to watch.", ResultCode::InvalidInput);
			const fs::path root = rootDirectory(folder);
			if (std::find(roots.begin(), roots.end(), root) != roots.end())
				return Result::Failure("The folder " + quoted(root) + " is already being watched.", ResultCode::InvalidInput);
			roots.push_back(root);
		}

		for (std::size_t index = 0; index < folders.size(); ++index)
		{
			if (folders[index].action != WatchedFolderAction::Archive)
				continue;
			const fs::path archive = archiveDirectory(folders[index], roots[index]);
			if (archive == roots[index])
				return Result::Failure("The archive folder must be different from the watched folder " + quoted(roots[index]) + ".", ResultCode::InvalidInput);
			// Two folders archiving into each other would move files forever.
			if (std::find(roots.begin(), roots.end(), archive) != roots.end())
				return Result::Failure("The folder " + quoted(archive) + " cannot be both an archive folder and a watched folder.", ResultCode::InvalidInput);
		}
	}
	catch (const std::exception &)
	{
		return Result::Failure("One of the watched folders has an invalid path.", ResultCode::InvalidInput);
	}
	return Result::Success();
}

void WatchedFolderService::configure(std::vector<WatchedFolder> folders)
{
	std::string startError;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (stopping_)
			return;
		folders_ = std::move(folders);
		++generation_;
		changed_.notify_all();

		if (running_ || std::none_of(folders_.begin(), folders_.end(), isEnabled))
			return;
		// A worker that ran out of folders has already left its loop.
		if (worker_.joinable())
			worker_.join();
		try
		{
			worker_ = std::thread(&WatchedFolderService::run, this);
			running_ = true;
			return;
		}
		catch (const std::system_error &error)
		{
			startError = error.what();
		}
	}
	Utils::Logger::error(logCategory, "Unable to start the watched folder thread: " + startError);
	addEvent(WatchedFolderEvent::Kind::Failed, {}, "Watched folders could not be started. Restart Hypertube to try again.");
}

void WatchedFolderService::stop()
{
	std::thread finished;
	{
		std::unique_lock<std::mutex> lock(mutex_);
		stopping_ = true;
		changed_.notify_all();
		// Waiting for the flag rather than joining right away makes concurrent
		// callers all return after the last import.
		changed_.wait(lock, [this] { return !running_; });
		finished.swap(worker_);
	}
	if (finished.joinable())
		finished.join();
}

std::vector<WatchedFolderEvent> WatchedFolderService::drainEvents()
{
	std::deque<WatchedFolderEvent> events;
	{
		std::lock_guard<std::mutex> lock(eventsMutex_);
		events.swap(events_);
	}
	return {std::make_move_iterator(events.begin()), std::make_move_iterator(events.end())};
}

void WatchedFolderService::addEvent(WatchedFolderEvent::Kind kind, const fs::path &path, const std::string &message)
{
	WatchedFolderEvent event{kind, path.string(), message};
	std::lock_guard<std::mutex> lock(eventsMutex_);
	events_.push_back(std::move(event));
	while (events_.size() > maxPendingEvents)
		events_.pop_front();
}

bool WatchedFolderService::interrupted()
{
	std::lock_guard<std::mutex> lock(mutex_);
	return stopping_ || generation_ != appliedGeneration_;
}

void WatchedFolderService::run()
{
	// A zero interval would keep a core busy.
	const auto interval = std::max(options_.pollInterval, std::chrono::milliseconds(1));
	std::unique_lock<std::mutex> lock(mutex_);
	while (!stopping_)
	{
		const bool active = std::any_of(folders_.begin(), folders_.end(), isEnabled);
		if (generation_ != appliedGeneration_)
		{
			const auto folders = folders_;
			appliedGeneration_ = generation_;
			lock.unlock();
			try
			{
				applyFolders(folders);
			}
			catch (const std::exception &error)
			{
				Utils::Logger::error(logCategory, "Unable to apply the watched folders: " + std::string(error.what()));
			}
			lock.lock();
			// The settings may have changed again in the meantime.
			if (generation_ != appliedGeneration_)
				continue;
		}
		if (!active)
			break;

		lock.unlock();
		++scanNumber_;
		for (auto &folder : states_)
		{
			if (!folder.settings.enabled)
				continue;
			if (interrupted())
				break;
			try
			{
				scan(folder);
			}
			catch (const std::exception &error)
			{
				reportUnavailable(folder, error.what());
			}
		}
		lock.lock();
		changed_.wait_for(lock, interval, [this] { return stopping_ || generation_ != appliedGeneration_; });
	}
	running_ = false;
	changed_.notify_all();
}

void WatchedFolderService::applyFolders(const std::vector<WatchedFolder> &folders)
{
	if (!historyLoaded_)
		loadHistory();
	std::vector<FolderState> next;
	for (const auto &settings : folders)
	{
		if (isBlank(settings.path))
			continue;
		const fs::path root = rootDirectory(settings);
		const auto hasRoot = [&root](const FolderState &state) { return state.root == root; };
		if (std::any_of(next.begin(), next.end(), hasRoot))
			continue;

		FolderState state;
		if (const auto previous = std::find_if(states_.begin(), states_.end(), hasRoot); previous != states_.end())
			state = std::move(*previous);
		state.settings = settings;
		state.root = root;
		state.archive = archiveDirectory(settings, root);
		next.push_back(std::move(state));
	}
	states_ = std::move(next);
	// A folder that is added again later starts afresh.
	std::erase_if(history_, [this](const auto &item)
	{
		return std::none_of(states_.begin(), states_.end(),
			[&item](const FolderState &state) { return isInside(item.first, state.root); });
	});
}

void WatchedFolderService::loadHistory()
{
	historyLoaded_ = true;
	if (options_.historyFile.empty())
		return;
	// One file per line: size, modification time, path. A damaged line only
	// means that its file is added again, and recognized as a duplicate.
	std::ifstream input(options_.historyFile, std::ios::binary);
	std::uintmax_t size = 0;
	std::int64_t modified = 0;
	std::string path;
	while (input >> size >> modified && input.get() == ' ' && std::getline(input, path))
	{
		FileVersion version;
		version.size = size;
		version.modified = fs::file_time_type(fs::file_time_type::duration(modified));
		history_.emplace(fs::path(std::u8string(path.begin(), path.end())), version);
	}
}

void WatchedFolderService::saveHistory()
{
	if (options_.historyFile.empty())
		return;
	std::string content;
	const auto append = [&content](const fs::path &path, const FileVersion &version)
	{
		const std::u8string name = path.u8string();
		const std::string text(name.begin(), name.end());
		if (text.find('\n') != std::string::npos)
			return;
		content += std::to_string(version.size) + ' '
			+ std::to_string(static_cast<std::int64_t>(version.modified.time_since_epoch().count())) + ' ' + text + '\n';
	};
	for (const auto &[path, version] : history_)
		append(path, version);
	for (const auto &folder : states_)
		for (const auto &[path, file] : folder.files)
			if (file.remembered)
				append(path, file.version);
	std::string error;
	if (!Utils::FileUtils::durableWriteFile(options_.historyFile, content, error))
		Utils::Logger::warning(logCategory, "The list of added files could not be saved: " + error);
}

void WatchedFolderService::reportUnavailable(FolderState &folder, const std::string &reason)
{
	if (folder.unavailableReported)
		return;
	folder.unavailableReported = true;
	const std::string message = "The watched folder " + quoted(folder.root) + " cannot be read: " + reason;
	Utils::Logger::warning(logCategory, message);
	addEvent(WatchedFolderEvent::Kind::Failed, folder.root, message);
}

bool WatchedFolderService::isArchive(const FolderState &folder, const fs::path &directory) const
{
	// The folder's own archive is skipped whatever its action is: switching from
	// Archive to Keep must not import the archived files again.
	if (directory != folder.root && isSameDirectory(directory, folder.archive))
		return true;
	return std::any_of(states_.begin(), states_.end(), [&directory](const FolderState &other)
	{
		return other.settings.action == WatchedFolderAction::Archive && isSameDirectory(directory, other.archive);
	});
}

bool WatchedFolderService::readVersion(const fs::path &path, FileVersion &version)
{
	// Not read from the directory entry: Windows keeps an outdated size there
	// while the file is being written.
	std::error_code error;
	version.size = fs::file_size(path, error);
	if (error)
		return false;
	version.modified = fs::last_write_time(path, error);
	return !error;
}

bool WatchedFolderService::collectFiles(FolderState &folder)
{
	struct Directory
	{
		fs::path path;
		std::size_t depth;
	};
	std::vector<Directory> pending{{folder.root, 0}};
	std::vector<fs::path> unreadable;

	if (isArchive(folder, folder.root))
	{
		reportUnavailable(folder, "it is also used as an archive folder.");
		return false;
	}

	while (!pending.empty())
	{
		const Directory directory = std::move(pending.back());
		pending.pop_back();

		std::error_code error;
		fs::directory_iterator entry(directory.path, error);
		for (; !error && entry != fs::directory_iterator(); entry.increment(error))
		{
			if (interrupted())
				return false;

			// The type of the entry itself, so links are never followed. A link to
			// a file of this folder would only add the same torrent twice.
			std::error_code entryError;
			const fs::path &path = entry->path();
			const auto type = entry->symlink_status(entryError).type();
			if (entryError)
				continue;
			if (type == fs::file_type::directory)
			{
				if (folder.settings.recursive && directory.depth < options_.maxDepth && !isHidden(path) && !isArchive(folder, path))
					pending.push_back({path, directory.depth + 1});
				continue;
			}
			FileVersion version;
			if (type != fs::file_type::regular || !hasTorrentExtension(path) || isHidden(path) ||
				!readVersion(path, version) || version.size == 0)
				continue;

			FileState &file = folder.files[path];
			if (file.lastScan == 0 || file.version != version)
			{
				// Measured with our own clock: the one of a network share can differ.
				file = {};
				file.version = version;
				file.stableSince = std::chrono::steady_clock::now();
				if (const auto known = history_.find(path); known != history_.end())
				{
					file.handled = file.remembered = known->second == version;
					history_.erase(known);
				}
			}
			file.lastScan = scanNumber_;
		}
		if (error)
		{
			if (directory.depth == 0)
			{
				// The known files are kept, so that they are not imported again when
				// a disconnected drive comes back.
				reportUnavailable(folder, error.message());
				return false;
			}
			unreadable.push_back(directory.path);
		}
	}

	std::erase_if(folder.files, [this, &unreadable](const auto &item)
	{
		return item.second.lastScan != scanNumber_ &&
			std::none_of(unreadable.begin(), unreadable.end(), [&item](const fs::path &directory) { return isInside(item.first, directory); });
	});
	return true;
}

void WatchedFolderService::scan(FolderState &folder)
{
	if (!collectFiles(folder))
		return;
	if (folder.unavailableReported)
	{
		folder.unavailableReported = false;
		Utils::Logger::info(logCategory, "The watched folder " + quoted(folder.root) + " is available again");
	}

	const auto now = std::chrono::steady_clock::now();
	std::vector<AcceptedFile> accepted;
	for (auto &[path, file] : folder.files)
	{
		if (file.handled || file.lastScan != scanNumber_ || now - file.stableSince < options_.stableFor)
			continue;
		if (interrupted())
			break;
		try
		{
			if (auto added = importFile(folder, path, file))
				accepted.push_back(std::move(*added));
		}
		catch (const std::exception &error)
		{
			file.handled = true;
			Utils::Logger::error(logCategory, "Unable to process a watched file: " + std::string(error.what()));
		}
	}
	// Also after an interruption: these torrents are in the client.
	if (!accepted.empty())
		finishFiles(folder, accepted);
}

void WatchedFolderService::finishFiles(FolderState &folder, const std::vector<AcceptedFile> &accepted)
{
	Result saved = Result::Success();
	try
	{
		if (saver_)
			saved = saver_();
	}
	catch (const std::exception &error)
	{
		saved = Result::Failure(error.what());
	}
	const bool keep = folder.settings.action == WatchedFolderAction::Keep;
	if (!saved)
	{
		const std::string message = "The list of torrents could not be saved, so the files added from "
			+ quoted(folder.root) + " stay there: " + saved.message;
		Utils::Logger::warning(logCategory, message);
		if (!keep)
			addEvent(WatchedFolderEvent::Kind::Failed, folder.root, message);
		return;
	}
	for (const auto &item : accepted)
	{
		auto &file = folder.files.at(item.path);
		if (keep)
			file.remembered = true;
		else
			finishFile(folder, item.path, file, item.duplicate);
	}
	if (keep)
		saveHistory();
}

std::optional<WatchedFolderService::AcceptedFile> WatchedFolderService::importFile(const FolderState &folder,
	const fs::path &path, FileState &file)
{
	// Earlier imports of the same scan may have taken a while.
	FileVersion current;
	if (!readVersion(path, current) || current != file.version)
		return std::nullopt;

	const std::string name = quoted(path.filename());
	const auto fail = [&](const std::string &reason)
	{
		Utils::Logger::warning(logCategory, "Could not add " + quoted(path) + ": " + reason);
		addEvent(WatchedFolderEvent::Kind::Failed, path, "Could not add " + name + ": " + reason);
	};

	if (file.version.size > options_.maxFileSize)
	{
		file.handled = true;
		fail("the file is too large to be a torrent file.");
		return std::nullopt;
	}

	std::ifstream input(path, std::ios::binary);
	const int firstByte = input.get();
	if (!input)
	{
		// Permissions and locks change without a new modification time, so only
		// the report happens once.
		if (!file.unreadableReported)
		{
			file.unreadableReported = true;
			fail("the file cannot be read.");
		}
		return std::nullopt;
	}
	// An open file cannot be moved on Windows.
	input.close();

	file.handled = true;
	if (firstByte != 'd')
	{
		fail("it is not a valid torrent file.");
		return std::nullopt;
	}

	Result result = Result::Failure("an unexpected error occurred.");
	try
	{
		result = importer_(path.string(), folder.settings.downloadPath, folder.settings.startPaused);
	}
	catch (const std::exception &error)
	{
		result = Result::Failure(error.what());
	}
	catch (...)
	{
	}

	const bool duplicate = !result && result.code == ResultCode::Duplicate;
	if (!result && !duplicate)
	{
		fail(result.message.empty() ? "an unexpected error occurred." : result.message);
		return std::nullopt;
	}

	Utils::Logger::info(logCategory, (duplicate ? "Already added: " : "Added ") + quoted(path));
	addEvent(duplicate ? WatchedFolderEvent::Kind::Duplicate : WatchedFolderEvent::Kind::Imported, path,
		duplicate ? name + " is already in your torrents." : "Added " + name + ".");
	return AcceptedFile{path, duplicate};
}

void WatchedFolderService::finishFile(const FolderState &folder, const fs::path &path, const FileState &file, bool duplicate)
{
	// A newer version written during the import has not been added yet.
	FileVersion current;
	if (!readVersion(path, current) || current != file.version)
		return;

	const bool archive = folder.settings.action == WatchedFolderAction::Archive;
	std::error_code error;
	if (archive)
		error = moveToDirectory(path, folder.archive);
	else
		fs::remove(path, error);
	if (!error)
		return;

	const std::string message = quoted(path.filename()) + (duplicate ? " is already in your torrents" : " was added") +
		", but the file could not be " + (archive ? "moved to " + quoted(folder.archive) : std::string("deleted")) + ": " + error.message();
	Utils::Logger::warning(logCategory, message);
	addEvent(WatchedFolderEvent::Kind::Failed, path, message);
}
