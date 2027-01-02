#include <gtest/gtest.h>
#include "Logger.hpp"
#include "WatchedFolderService.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Kind = WatchedFolderEvent::Kind;

namespace
{
const std::string torrentContent = "d4:infod4:name4:testee";

struct ImportCall
{
	std::string path;
	std::string downloadPath;
	bool startPaused = false;
};
} // namespace

class WatchedFolderServiceTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		std::random_device random;
		testDir = fs::temp_directory_path() / ("hypertube_watch_" + std::to_string(random()) + "_" + std::to_string(random()));
		watched = testDir / "watched";
		fs::create_directories(watched);
		Utils::Logger::initialize(testDir / "test.log");
	}

	void TearDown() override
	{
		service.reset();
		Utils::Logger::initialize("");
		std::error_code error;
		fs::remove_all(testDir, error);
	}

	static WatchedFolderService::Options fastOptions()
	{
		WatchedFolderService::Options options;
		options.pollInterval = 10ms;
		options.stableFor = 20ms;
		return options;
	}

	void start(WatchedFolderService::Options options = fastOptions())
	{
		service = std::make_unique<WatchedFolderService>([this](const std::string &path, const std::string &downloadPath, bool startPaused)
		{
			std::function<Result(const std::string &)> answer;
			{
				std::lock_guard<std::mutex> lock(mutex);
				calls.push_back({path, downloadPath, startPaused});
				answer = importResult;
			}
			return answer ? answer(path) : Result::Success();
		}, [this]
		{
			++saves;
			return canSave ? Result::Success() : Result::Failure("the disk is full");
		}, options);
	}

	void setImportResult(std::function<Result(const std::string &)> result)
	{
		std::lock_guard<std::mutex> lock(mutex);
		importResult = std::move(result);
	}

	WatchedFolder folder(WatchedFolderAction action = WatchedFolderAction::Keep) const
	{
		WatchedFolder value;
		value.path = watched.string();
		value.action = action;
		return value;
	}

	static void write(const fs::path &path, const std::string &content = torrentContent)
	{
		fs::create_directories(path.parent_path());
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << content;
	}

	static std::string read(const fs::path &path)
	{
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	static bool waitFor(const std::function<bool()> &condition)
	{
		const auto deadline = std::chrono::steady_clock::now() + 5s;
		while (!condition())
		{
			if (std::chrono::steady_clock::now() > deadline)
				return false;
			std::this_thread::sleep_for(2ms);
		}
		return true;
	}

	std::vector<ImportCall> importCalls()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return calls;
	}

	std::size_t callCount() { return importCalls().size(); }

	std::size_t callCount(const fs::path &path)
	{
		const auto all = importCalls();
		return static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [&path](const ImportCall &call) { return call.path == path.string(); }));
	}

	std::size_t eventCount(Kind kind)
	{
		collectEvents();
		return static_cast<std::size_t>(std::count_if(events.begin(), events.end(), [kind](const WatchedFolderEvent &event) { return event.kind == kind; }));
	}

	void collectEvents()
	{
		const auto drained = service->drainEvents();
		events.insert(events.end(), drained.begin(), drained.end());
	}

	// Proves that several scans have run since the call, without guessing their
	// duration: a new file needs at least one scan to be seen and one to be added.
	void waitForMoreScans()
	{
		for (int round = 0; round < 2; ++round)
		{
			const fs::path marker = watched / ("marker" + std::to_string(markers++) + ".torrent");
			write(marker);
			ASSERT_TRUE(waitFor([&] { return callCount(marker) == 1; }));
		}
	}

	fs::path testDir;
	fs::path watched;
	std::mutex mutex;
	std::vector<ImportCall> calls;
	std::function<Result(const std::string &)> importResult;
	// Used by importers, which can outlive the body of a test.
	std::string importedContent;
	std::atomic<int> saves = 0;
	std::atomic<bool> canSave = true;
	std::atomic<int> attempts = 0;
	std::atomic<bool> started = false;
	std::atomic<bool> finished = false;
	std::vector<WatchedFolderEvent> events;
	int markers = 0;
	// Last, so that the worker stops before the members it uses are destroyed.
	std::unique_ptr<WatchedFolderService> service;
};

TEST_F(WatchedFolderServiceTest, FileIsNotDeletedUntilTheTorrentIsSaved)
{
	canSave = false;
	write(watched / "only-copy.torrent");
	start();
	service->configure({folder(WatchedFolderAction::Delete)});
	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 1; }));
	EXPECT_TRUE(fs::exists(watched / "only-copy.torrent"));

	// At the next start the torrent is a duplicate, and the file can go.
	canSave = true;
	setImportResult([](const std::string &) { return Result::Failure("known", ResultCode::Duplicate); });
	start();
	service->configure({folder(WatchedFolderAction::Delete)});
	EXPECT_TRUE(waitFor([&] { return !fs::exists(watched / "only-copy.torrent"); }));
}

TEST_F(WatchedFolderServiceTest, FileLeftInPlaceIsNotAddedAgainAfterARestart)
{
	auto options = fastOptions();
	options.historyFile = testDir / "history.txt";
	const fs::path added = watched / fs::path(u8"déjà vu.torrent");
	write(added);
	start(options);
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return fs::exists(options.historyFile); }));
	EXPECT_EQ(callCount(added), 1U);

	start(options);
	service->configure({folder()});
	waitForMoreScans();
	EXPECT_EQ(callCount(added), 1U);

	// A new version of the file is a new request.
	service->stop();
	write(added, torrentContent + "e");
	start(options);
	service->configure({folder()});
	EXPECT_TRUE(waitFor([&] { return callCount(added) == 2; }));
}

TEST_F(WatchedFolderServiceTest, ImportsExistingFilesWithTheFolderSettings)
{
	write(watched / "first.torrent");
	write(watched / "second.TORRENT");
	write(watched / "notes.txt");
	write(watched / ".hidden.torrent");
	write(watched / "empty.torrent", "");
	start();
	auto settings = folder();
	settings.downloadPath = "somewhere";
	settings.startPaused = true;
	service->configure({settings});

	ASSERT_TRUE(waitFor([&] { return callCount() >= 2; }));
	waitForMoreScans();

	EXPECT_EQ(callCount(watched / "first.torrent"), 1u);
	EXPECT_EQ(callCount(watched / "second.TORRENT"), 1u);
	EXPECT_EQ(callCount(), 4u);
	EXPECT_EQ(importCalls().front().downloadPath, "somewhere");
	EXPECT_TRUE(importCalls().front().startPaused);
	// The event of the last file follows its import.
	EXPECT_TRUE(waitFor([&] { return eventCount(Kind::Imported) == 4; }));
	EXPECT_EQ(eventCount(Kind::Failed), 0u);
}

TEST_F(WatchedFolderServiceTest, ImportsFileAddedLater)
{
	start();
	service->configure({folder()});
	write(watched / "later.torrent");

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Imported) == 1; }));
	EXPECT_EQ(events.front().path, (watched / "later.torrent").string());
	EXPECT_EQ(events.front().message, "Added 'later.torrent'.");
	EXPECT_EQ(importCalls().front().downloadPath, "");
	EXPECT_FALSE(importCalls().front().startPaused);
}

TEST_F(WatchedFolderServiceTest, WaitsUntilAFileIsCompletelyWritten)
{
	auto options = fastOptions();
	options.stableFor = 400ms;
	setImportResult([this](const std::string &path)
	{
		const std::string content = read(path);
		std::lock_guard<std::mutex> lock(mutex);
		importedContent = content;
		return Result::Success();
	});
	start(options);
	service->configure({folder()});

	const fs::path path = watched / "partial.torrent";
	std::string expected = "d";
	write(path, expected);
	for (int part = 0; part < 25; ++part)
	{
		std::this_thread::sleep_for(20ms);
		std::ofstream(path, std::ios::binary | std::ios::app) << "part";
		expected += "part";
	}

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Imported) == 1; }));
	EXPECT_EQ(callCount(), 1u);
	std::lock_guard<std::mutex> lock(mutex);
	EXPECT_EQ(importedContent, expected);
}

TEST_F(WatchedFolderServiceTest, KeptFileIsImportedOnce)
{
	const fs::path path = watched / "kept.torrent";
	write(path);
	start();
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return callCount() == 1; }));
	waitForMoreScans();

	// Neither another setting nor a pause makes the service forget the file.
	auto settings = folder();
	settings.enabled = false;
	service->configure({settings});
	settings.enabled = true;
	settings.startPaused = true;
	service->configure({settings});
	waitForMoreScans();

	EXPECT_EQ(callCount(path), 1u);
	EXPECT_TRUE(fs::exists(path));
}

TEST_F(WatchedFolderServiceTest, FileThatComesBackIsImportedAgain)
{
	const fs::path path = watched / "again.torrent";
	write(path);
	const auto modified = fs::last_write_time(path);
	start();
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return callCount(path) == 1; }));

	fs::remove(path);
	waitForMoreScans();
	write(path);
	fs::last_write_time(path, modified);
	EXPECT_TRUE(waitFor([&] { return callCount(path) == 2; }));
}

TEST_F(WatchedFolderServiceTest, ArchivesAfterImport)
{
	write(watched / "done.torrent");
	start();
	service->configure({folder(WatchedFolderAction::Archive)});

	ASSERT_TRUE(waitFor([&] { return !fs::exists(watched / "done.torrent"); }));
	EXPECT_EQ(read(watched / "imported" / "done.torrent"), torrentContent);
	EXPECT_EQ(callCount(), 1u);
	EXPECT_EQ(eventCount(Kind::Failed), 0u);
}

TEST_F(WatchedFolderServiceTest, ArchiveNeverOverwrites)
{
	const fs::path archive = testDir / "archive";
	write(archive / "same.torrent", "dolder");
	write(archive / "same (1).torrent", "dold");
	write(watched / "same.torrent");
	start();
	auto settings = folder(WatchedFolderAction::Archive);
	settings.archivePath = archive.string();
	service->configure({settings});

	ASSERT_TRUE(waitFor([&] { return !fs::exists(watched / "same.torrent"); }));
	EXPECT_EQ(read(archive / "same.torrent"), "dolder");
	EXPECT_EQ(read(archive / "same (1).torrent"), "dold");
	EXPECT_EQ(read(archive / "same (2).torrent"), torrentContent);
}

TEST_F(WatchedFolderServiceTest, FailedArchiveKeepsTheFileAndExplains)
{
	const fs::path notADirectory = testDir / "occupied";
	write(notADirectory, "file");
	write(watched / "stuck.torrent");
	start();
	auto settings = folder(WatchedFolderAction::Archive);
	settings.archivePath = notADirectory.string();
	service->configure({settings});

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 1; }));
	EXPECT_NE(events.back().message.find("was added, but the file could not be moved"), std::string::npos);
	waitForMoreScans();
	EXPECT_EQ(callCount(watched / "stuck.torrent"), 1u);
	EXPECT_EQ(read(watched / "stuck.torrent"), torrentContent);
}

TEST_F(WatchedFolderServiceTest, DeletesAfterImport)
{
	write(watched / "done.torrent");
	start();
	service->configure({folder(WatchedFolderAction::Delete)});

	EXPECT_TRUE(waitFor([&] { return !fs::exists(watched / "done.torrent"); }));
	EXPECT_EQ(callCount(), 1u);
}

TEST_F(WatchedFolderServiceTest, DoesNotDeleteAFileChangedDuringImport)
{
	const fs::path path = watched / "changing.torrent";
	write(path);
	setImportResult([this](const std::string &file)
	{
		if (++attempts == 1)
			write(file, "dnewer content");
		return Result::Success();
	});
	start();
	service->configure({folder(WatchedFolderAction::Delete)});

	// The second version is imported in turn, and only then deleted.
	ASSERT_TRUE(waitFor([&] { return !fs::exists(path); }));
	EXPECT_EQ(attempts, 2);
}

TEST_F(WatchedFolderServiceTest, DuplicateGetsTheSameAction)
{
	write(watched / "known.torrent");
	setImportResult([](const std::string &) { return Result::Failure("Torrent is already added", ResultCode::Duplicate); });
	start();
	service->configure({folder(WatchedFolderAction::Delete)});

	ASSERT_TRUE(waitFor([&] { return !fs::exists(watched / "known.torrent"); }));
	EXPECT_EQ(eventCount(Kind::Duplicate), 1u);
	EXPECT_EQ(eventCount(Kind::Failed), 0u);
}

TEST_F(WatchedFolderServiceTest, FailedImportIsRetriedOnlyAfterAChange)
{
	const fs::path path = watched / "broken.torrent";
	write(path);
	setImportResult([path](const std::string &file) { return file == path.string() ? Result::Failure("disk full") : Result::Success(); });
	start();
	auto settings = folder(WatchedFolderAction::Delete);
	service->configure({settings});

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 1; }));
	EXPECT_EQ(events.back().message, "Could not add 'broken.torrent': disk full");
	waitForMoreScans();
	EXPECT_EQ(callCount(path), 1u);
	EXPECT_EQ(eventCount(Kind::Failed), 1u);
	EXPECT_EQ(read(path), torrentContent);

	setImportResult(nullptr);
	write(path, torrentContent + " changed");
	EXPECT_TRUE(waitFor([&] { return !fs::exists(path); }));
	EXPECT_EQ(callCount(path), 2u);
}

TEST_F(WatchedFolderServiceTest, ImporterExceptionIsReported)
{
	const fs::path path = watched / "throws.torrent";
	write(path);
	setImportResult([path](const std::string &file) -> Result
	{
		if (file == path.string())
			throw std::runtime_error("unexpected");
		return Result::Success();
	});
	start();
	service->configure({folder()});

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 1; }));
	waitForMoreScans();
	EXPECT_EQ(callCount(path), 1u);
}

TEST_F(WatchedFolderServiceTest, SubfoldersAreIgnoredByDefault)
{
	write(watched / "sub" / "nested.torrent");
	start();
	service->configure({folder()});
	waitForMoreScans();
	EXPECT_EQ(callCount(watched / "sub" / "nested.torrent"), 0u);
}

TEST_F(WatchedFolderServiceTest, RecursionIsBounded)
{
	write(watched / "1" / "near.torrent");
	write(watched / "1" / "2" / "limit.torrent");
	write(watched / "1" / "2" / "3" / "far.torrent");
	auto options = fastOptions();
	options.maxDepth = 2;
	start(options);
	auto settings = folder();
	settings.recursive = true;
	service->configure({settings});

	ASSERT_TRUE(waitFor([&] { return callCount() >= 2; }));
	waitForMoreScans();
	EXPECT_EQ(callCount(watched / "1" / "near.torrent"), 1u);
	EXPECT_EQ(callCount(watched / "1" / "2" / "limit.torrent"), 1u);
	EXPECT_EQ(callCount(watched / "1" / "2" / "3" / "far.torrent"), 0u);
}

TEST_F(WatchedFolderServiceTest, LinksAreNotFollowed)
{
	write(testDir / "outside" / "target.torrent");
	std::error_code error;
	fs::create_symlink(testDir / "outside" / "target.torrent", watched / "link.torrent", error);
	if (!error)
		fs::create_directory_symlink(testDir / "outside", watched / "linked", error);
	if (error)
		GTEST_SKIP() << "Symbolic links are not available";
	start();
	auto settings = folder();
	settings.recursive = true;
	service->configure({settings});
	waitForMoreScans();
	EXPECT_EQ(callCount(), 2u); // Only the two markers.
}

TEST_F(WatchedFolderServiceTest, ArchiveInsideARecursiveFolderIsNotImported)
{
	write(watched / "sub" / "nested.torrent");
	start();
	auto settings = folder(WatchedFolderAction::Archive);
	settings.recursive = true;
	service->configure({settings});
	ASSERT_TRUE(waitFor([&] { return fs::exists(watched / "imported" / "nested.torrent") && !fs::exists(watched / "sub" / "nested.torrent"); }));
	waitForMoreScans();
	EXPECT_EQ(callCount(), 3u);

	// Archived files stay out even when new files are no longer archived.
	settings.action = WatchedFolderAction::Keep;
	service->configure({settings});
	waitForMoreScans();
	EXPECT_EQ(callCount(), 5u);
}

TEST_F(WatchedFolderServiceTest, MissingFolderIsReportedOnceUntilItReturns)
{
	const fs::path missing = testDir / "missing";
	auto settings = folder();
	settings.path = missing.string();
	start();
	service->configure({settings, folder()});

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 1; }));
	EXPECT_EQ(events.front().path, missing.string());
	waitForMoreScans();
	EXPECT_EQ(eventCount(Kind::Failed), 1u);

	write(missing / "back.torrent");
	ASSERT_TRUE(waitFor([&] { return callCount(missing / "back.torrent") == 1; }));
	fs::remove_all(missing);
	EXPECT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 2; }));
}

TEST_F(WatchedFolderServiceTest, InvalidFilesAreReportedOnceWithoutImport)
{
	auto options = fastOptions();
	options.maxFileSize = 64;
	write(watched / "page.torrent", "<html></html>");
	write(watched / "huge.torrent", "d" + std::string(100, 'x'));
	start(options);
	service->configure({folder(WatchedFolderAction::Delete)});

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 2; }));
	waitForMoreScans();
	EXPECT_EQ(eventCount(Kind::Failed), 2u);
	EXPECT_EQ(callCount(watched / "page.torrent"), 0u);
	EXPECT_EQ(callCount(watched / "huge.torrent"), 0u);
	EXPECT_TRUE(fs::exists(watched / "page.torrent"));
	EXPECT_TRUE(fs::exists(watched / "huge.torrent"));
}

TEST_F(WatchedFolderServiceTest, UnreadableFileIsImportedOnceItCanBeRead)
{
	const fs::path path = watched / "locked.torrent";
	write(path);
	fs::permissions(path, fs::perms::none);
	if (std::ifstream(path).is_open())
		GTEST_SKIP() << "Permissions do not apply to this user or platform";
	start();
	service->configure({folder()});

	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Failed) == 1; }));
	waitForMoreScans();
	EXPECT_EQ(eventCount(Kind::Failed), 1u);
	fs::permissions(path, fs::perms::owner_all);
	EXPECT_TRUE(waitFor([&] { return callCount(path) == 1; }));
}

TEST_F(WatchedFolderServiceTest, EmptyConfigurationStopsImporting)
{
	start();
	service->configure({folder()});
	waitForMoreScans();
	const auto before = callCount();

	service->configure({});
	write(watched / "ignored.torrent");
	std::this_thread::sleep_for(100ms);
	EXPECT_EQ(callCount(), before);

	service->configure({folder()});
	EXPECT_TRUE(waitFor([&] { return callCount(watched / "ignored.torrent") == 1; }));
}

TEST_F(WatchedFolderServiceTest, StopInterruptsTheWaitAndIsFinal)
{
	auto options = fastOptions();
	options.pollInterval = 1h;
	options.stableFor = 0ms;
	write(watched / "first.torrent");
	start(options);
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return eventCount(Kind::Imported) == 1; }));

	const auto begin = std::chrono::steady_clock::now();
	service->stop();
	service->stop();
	EXPECT_LT(std::chrono::steady_clock::now() - begin, 2s);

	write(watched / "second.torrent");
	service->configure({folder()});
	std::this_thread::sleep_for(50ms);
	EXPECT_EQ(callCount(), 1u);
}

TEST_F(WatchedFolderServiceTest, ConfigureWakesTheWorker)
{
	auto options = fastOptions();
	options.pollInterval = 1h;
	options.stableFor = 0ms;
	write(watched / "first.torrent");
	write(testDir / "other" / "second.torrent");
	start(options);
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return callCount() == 1; }));

	auto other = folder();
	other.path = (testDir / "other").string();
	service->configure({folder(), other});
	EXPECT_TRUE(waitFor([&] { return callCount() == 2; }));
}

TEST_F(WatchedFolderServiceTest, StopWaitsForTheImportInProgress)
{
	write(watched / "first.torrent");
	write(watched / "second.torrent");
	setImportResult([this](const std::string &)
	{
		started = true;
		std::this_thread::sleep_for(100ms);
		finished = true;
		return Result::Success();
	});
	start();
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return started.load(); }));

	std::thread other([&] { service->stop(); EXPECT_TRUE(finished); });
	service->stop();
	EXPECT_TRUE(finished);
	other.join();
	EXPECT_EQ(callCount(), 1u);
}

TEST_F(WatchedFolderServiceTest, EventQueueIsBounded)
{
	const std::size_t count = WatchedFolderService::maxPendingEvents + 20;
	for (std::size_t index = 0; index < count; ++index)
		write(watched / (std::to_string(index) + ".torrent"));
	start();
	service->configure({folder()});
	ASSERT_TRUE(waitFor([&] { return callCount() == count; }));
	service->stop();
	EXPECT_EQ(service->drainEvents().size(), WatchedFolderService::maxPendingEvents);
	EXPECT_TRUE(service->drainEvents().empty());
}

TEST_F(WatchedFolderServiceTest, ConcurrentConfigureAndStop)
{
	write(watched / "first.torrent");
	start();
	std::vector<std::thread> threads;
	for (int index = 0; index < 4; ++index)
	{
		threads.emplace_back([&]
		{
			for (int round = 0; round < 50; ++round)
			{
				service->configure(round % 2 == 0 ? std::vector<WatchedFolder>{folder()} : std::vector<WatchedFolder>{});
				service->drainEvents();
			}
		});
	}
	for (auto &thread : threads)
		thread.join();
	service->stop();
	const auto after = callCount();
	std::this_thread::sleep_for(30ms);
	EXPECT_EQ(callCount(), after);
}

TEST_F(WatchedFolderServiceTest, Validation)
{
	EXPECT_TRUE(WatchedFolderService::validate({}));
	EXPECT_TRUE(WatchedFolderService::validate({folder(WatchedFolderAction::Archive)}));

	auto empty = folder();
	empty.path = "  ";
	EXPECT_FALSE(WatchedFolderService::validate({empty}));

	auto same = folder();
	same.path = (watched / "sub" / ".." / "").string();
	EXPECT_FALSE(WatchedFolderService::validate({folder(), same}));

	auto home = folder();
	home.path = "~/watched";
	auto homeAgain = folder();
	homeAgain.path = "~/other/../watched/";
	EXPECT_TRUE(WatchedFolderService::validate({home}));
	EXPECT_FALSE(WatchedFolderService::validate({home, homeAgain}));

	auto archive = folder(WatchedFolderAction::Archive);
	archive.archivePath = (watched / "").string();
	EXPECT_FALSE(WatchedFolderService::validate({archive}));
	archive.archivePath = ".";
	EXPECT_FALSE(WatchedFolderService::validate({archive}));

	auto other = folder();
	other.path = (testDir / "other").string();
	archive.archivePath = other.path;
	EXPECT_TRUE(WatchedFolderService::validate({archive}));
	EXPECT_FALSE(WatchedFolderService::validate({archive, other}));

	std::vector<WatchedFolder> many;
	for (std::size_t index = 0; index < WatchedFolderService::maxFolders; ++index)
	{
		many.push_back(folder());
		many.back().path = (testDir / std::to_string(index)).string();
	}
	EXPECT_TRUE(WatchedFolderService::validate(many));
	many.push_back(folder());
	const Result tooMany = WatchedFolderService::validate(many);
	EXPECT_FALSE(tooMany);
	EXPECT_EQ(tooMany.code, ResultCode::InvalidInput);
}
