#include <gtest/gtest.h>

#include "TorrentManager.hpp"
#include "ConfigManager.hpp"

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/write_resume_data.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace
{
std::filesystem::path makeUniqueTestDirectory()
{
	const auto base = std::filesystem::temp_directory_path();
	std::random_device random;

	for (int attempt = 0; attempt < 100; ++attempt)
	{
		const auto candidate = base / ("hypertube-torrent-test-" +
			std::to_string(random()) + "-" + std::to_string(random()));
		std::error_code error;
		if (std::filesystem::create_directory(candidate, error))
			return candidate;
	}

	throw std::runtime_error("Unable to create unique torrent test directory");
}

class TorrentManagerTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		testDirectory = makeUniqueTestDirectory();
		std::filesystem::create_directories(testDirectory / "downloads");
	}

	void TearDown() override
	{
		std::error_code error;
		std::filesystem::remove_all(testDirectory, error);
	}

	std::filesystem::path writeTorrentFile()
	{
		const auto path = testDirectory / "fixture.torrent";
		std::string content = "d4:infod6:lengthi1e4:name7:fixture12:piece lengthi16384e6:pieces20:";
		content.append(20, '\0');
		content += "ee";
		std::ofstream file(path, std::ios::binary);
		file.write(content.data(), static_cast<std::streamsize>(content.size()));
		return path;
	}

	// A torrent whose payload is already complete in the download directory.
	std::filesystem::path writeCompleteTorrent()
	{
		const auto payload = testDirectory / "downloads" / "payload.bin";
		// Unique content: another test process on the local network could
		// otherwise supply the metadata and hide a restore failure.
		std::ofstream(payload, std::ios::binary) << testDirectory.string() << std::string(40000, 'x');
		lt::file_storage storage;
		lt::add_files(storage, payload.string());
		lt::create_torrent creator(storage, 16384, lt::create_torrent::v1_only);
		lt::set_piece_hashes(creator, (testDirectory / "downloads").string());
		const auto path = testDirectory / "complete.torrent";
		std::ofstream file(path, std::ios::binary);
		lt::bencode(std::ostream_iterator<char>(file), creator.generate());
		return path;
	}

	static TorrentConfigData toConfig(const PersistedTorrent &torrent)
	{
		return {torrent.magnetUri, torrent.savePath, torrent.torrentFilePath, torrent.resumeData};
	}

	static std::vector<PersistedTorrent> persist(TorrentManager &manager)
	{
		std::vector<ManagedTorrent> snapshot;
		EXPECT_TRUE(manager.getPersistenceSnapshot(snapshot));
		return manager.toPersistedTorrents(snapshot);
	}

	static bool waitForSeeding(TorrentManager &manager)
	{
		const auto handle = manager.getTorrentSnapshot().front().handle;
		for (int attempt = 0; attempt < 500; ++attempt)
		{
			if (handle.status().is_seeding)
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return false;
	}

	std::filesystem::path testDirectory;
};
}

TEST_F(TorrentManagerTest, RejectsDuplicateWithoutLeavingOrphanedTorrent)
{
	TorrentManager manager;
	const auto torrentPath = writeTorrentFile();
	const auto downloadPath = testDirectory / "downloads";

	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
	Result duplicate = manager.addTorrent(torrentPath.string(), downloadPath.string());
	EXPECT_FALSE(duplicate);
	EXPECT_EQ(duplicate.code, ResultCode::Duplicate);
	ASSERT_EQ(manager.getTorrentSnapshot().size(), 1u);

	const auto hash = manager.getTorrentSnapshot().front().hash;
	ASSERT_TRUE(manager.removeTorrent(hash, TorrentRemovalMode::KeepAllFiles));
	EXPECT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
}

TEST_F(TorrentManagerTest, RejectsInvalidInputsBeforeAdding)
{
	TorrentManager manager;
	Result missing = manager.addTorrent((testDirectory / "missing.torrent").string(), (testDirectory / "downloads").string());
	EXPECT_FALSE(missing);
	EXPECT_EQ(missing.code, ResultCode::InvalidInput);

	Result invalidMagnet = manager.addMagnetTorrent("https://example.invalid/not-a-magnet", (testDirectory / "downloads").string());
	EXPECT_FALSE(invalidMagnet);
	EXPECT_EQ(invalidMagnet.code, ResultCode::InvalidInput);
	EXPECT_TRUE(manager.getTorrentSnapshot().empty());
}

TEST_F(TorrentManagerTest, SupportsV2MagnetsAndDetectsDuplicates)
{
	TorrentManager manager;
	const std::string magnet = "magnet:?xt=urn:btmh:12200123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
	const auto downloadPath = testDirectory / "downloads";

	ASSERT_TRUE(manager.addMagnetTorrent(magnet, downloadPath.string()));
	const auto snapshot = manager.getTorrentSnapshot();
	ASSERT_EQ(snapshot.size(), 1u);
	EXPECT_TRUE(snapshot.front().hash.has_v2());

	Result duplicate = manager.addMagnetTorrent(magnet, downloadPath.string());
	EXPECT_FALSE(duplicate);
	EXPECT_EQ(duplicate.code, ResultCode::Duplicate);
}

TEST_F(TorrentManagerTest, FastResumeSnapshotCanRestoreTorrent)
{
	const auto torrentPath = writeTorrentFile();
	const auto downloadPath = testDirectory / "downloads";
	TorrentConfigData persisted;
	{
		TorrentManager manager;
		ASSERT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
		std::vector<ManagedTorrent> snapshot;
		ASSERT_TRUE(manager.getPersistenceSnapshot(snapshot, std::chrono::seconds(2)));
		ASSERT_EQ(snapshot.size(), 1u);
		ASSERT_FALSE(snapshot.front().resumeData.empty());
		persisted.magnetUri = lt::make_magnet_uri(snapshot.front().handle);
		persisted.savePath = downloadPath.string();
		persisted.torrentFilePath = torrentPath.string();
		persisted.resumeData = snapshot.front().resumeData;
	}

	TorrentManager restored;
	restored.addTorrentsFromConfig({persisted});
	ASSERT_EQ(restored.getTorrentSnapshot().size(), 1u);
}

TEST_F(TorrentManagerTest, CollectsFileDetailsOffTheCallingThread)
{
	TorrentManager manager;
	const auto torrentPath = writeTorrentFile();
	const auto downloadPath = testDirectory / "downloads";
	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
	const auto hash = manager.getTorrentSnapshot().front().hash;
	manager.requestDetailsRefresh(hash, TorrentDetailSection::Files);

	std::shared_ptr<const TorrentDetailsSnapshot> details;
	for (int attempt = 0; attempt < 100 && !details; ++attempt)
	{
		details = manager.getDetailsSnapshot(hash, TorrentDetailSection::Files);
		if (!details)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	ASSERT_TRUE(details);
	EXPECT_EQ(details->state, TorrentDetailState::Ready);
	EXPECT_GT(details->revision, 0u);
	ASSERT_EQ(details->files.size(), 1u);
	EXPECT_EQ(details->files.front().name, "fixture");
	EXPECT_EQ(details->files.front().size, 1);
}

TEST_F(TorrentManagerTest, CollectionRevisionChangesOnlyForSuccessfulMembershipChanges)
{
	TorrentManager manager;
	const auto initial = manager.getTorrentCollectionRevision();
	const auto torrentPath = writeTorrentFile();
	const auto downloadPath = testDirectory / "downloads";
	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
	const auto added = manager.getTorrentCollectionRevision();
	EXPECT_GT(added, initial);
	EXPECT_FALSE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
	EXPECT_EQ(manager.getTorrentCollectionRevision(), added);
	const auto hash = manager.getTorrentSnapshot().front().hash;
	ASSERT_TRUE(manager.removeTorrent(hash, TorrentRemovalMode::KeepAllFiles));
	EXPECT_GT(manager.getTorrentCollectionRevision(), added);
}

TEST_F(TorrentManagerTest, RefreshesStatusCacheWhenRequested)
{
	TorrentManager manager;
	const auto torrentPath = writeTorrentFile();
	const auto downloadPath = testDirectory / "downloads";
	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));
	const auto hash = manager.getTorrentSnapshot().front().hash;

	manager.requestStatusRefresh();
	std::optional<lt::torrent_status> status;
	for (int attempt = 0; attempt < 100 && !status; ++attempt)
	{
		status = manager.getCachedStatus(hash);
		if (!status)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	ASSERT_TRUE(status);
	EXPECT_EQ(status->name, "fixture");
}

TEST_F(TorrentManagerTest, PublishesAStableStatusRevisionBetweenRefreshes)
{
	TorrentManager manager;
	const auto torrentPath = writeTorrentFile();
	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), (testDirectory / "downloads").string()));

	const auto before = manager.getStatusRevision();
	manager.requestStatusRefresh();
	std::uint64_t refreshed = before;
	for (int attempt = 0; attempt < 100 && refreshed == before; ++attempt)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		refreshed = manager.getStatusRevision();
	}
	ASSERT_GT(refreshed, before);

	manager.requestStatusRefresh();
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ(manager.getStatusRevision(), refreshed);
}

TEST_F(TorrentManagerTest, EventDrainingDoesNotInterfereWithPersistenceAlerts)
{
	TorrentManager manager;
	const auto torrentPath = writeTorrentFile();
	const auto downloadPath = testDirectory / "downloads";
	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), downloadPath.string()));

	std::atomic<bool> stopDrain{false};
	std::thread drainWorker([&manager, &stopDrain] {
		while (!stopDrain.load())
		{
			auto events = manager.drainEvents();
			(void)events;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	});

	std::vector<ManagedTorrent> snapshot;
	Result persistenceResult = manager.getPersistenceSnapshot(snapshot, std::chrono::seconds(2));
	stopDrain.store(true);
	if (drainWorker.joinable())
		drainWorker.join();

	ASSERT_TRUE(persistenceResult);
	ASSERT_EQ(snapshot.size(), 1u);
	EXPECT_FALSE(snapshot.front().resumeData.empty());
}

TEST_F(TorrentManagerTest, HybridMagnetKeepsItsIdentityOnceMetadataArrives)
{
	std::ofstream(testDirectory / "payload.bin", std::ios::binary) << testDirectory.string() << std::string(40000, 'x');
	lt::file_storage storage;
	lt::add_files(storage, (testDirectory / "payload.bin").string());
	lt::create_torrent creator(storage, 16384);
	lt::set_piece_hashes(creator, testDirectory.string());
	std::vector<char> encoded;
	lt::bencode(std::back_inserter(encoded), creator.generate());
	const lt::torrent_info info(encoded, lt::from_span);
	ASSERT_TRUE(info.info_hashes().has_v1() && info.info_hashes().has_v2());

	TorrentManager manager;
	std::ostringstream magnet;
	magnet << "magnet:?xt=urn:btih:" << info.info_hashes().v1;
	ASSERT_TRUE(manager.addMagnetTorrent(magnet.str(), (testDirectory / "downloads").string()));
	const auto added = manager.getTorrentSnapshot().front();
	const auto section = info.info_section();
	ASSERT_TRUE(added.handle.set_metadata({section.data(), section.size()}));

	// The metadata event must reach the UI, tagged with the registered hash.
	std::optional<TorrentEvent> received;
	for (int attempt = 0; attempt < 500 && !received; ++attempt)
	{
		for (const auto &event : manager.drainEvents())
			if (event.message.rfind("Metadata received for", 0) == 0)
				received = event;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	ASSERT_TRUE(received);
	ASSERT_TRUE(added.handle.info_hashes().has_v2());
	EXPECT_EQ(received->hash, added.hash);

	std::vector<ManagedTorrent> snapshot;
	ASSERT_TRUE(manager.getPersistenceSnapshot(snapshot));
	ASSERT_EQ(snapshot.size(), 1u);
	EXPECT_FALSE(snapshot.front().resumeData.empty());
	EXPECT_EQ(snapshot.front().displayName, "payload.bin");
}

TEST_F(TorrentManagerTest, ReportsFinishedTorrentEvent)
{
	TorrentManager manager;
	ASSERT_TRUE(manager.addTorrent(writeCompleteTorrent().string(), (testDirectory / "downloads").string()));
	bool found = false;
	for (int attempt = 0; attempt < 500 && !found; ++attempt)
	{
		for (const auto &event : manager.drainEvents())
			found = found || event.message == "Torrent finished: payload.bin";
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_TRUE(found);
}

TEST_F(TorrentManagerTest, OnlyATorrentSeenDownloadingReportsACompletion)
{
	TorrentManager manager;
	ASSERT_TRUE(manager.addTorrent(writeCompleteTorrent().string(), (testDirectory / "downloads").string()));
	ASSERT_TRUE(waitForSeeding(manager));
	bool found = false;
	for (int attempt = 0; attempt < 300 && !found; ++attempt)
	{
		for (const auto &event : manager.drainEvents())
		{
			if (event.message.rfind("Torrent finished", 0) != 0)
				continue;
			found = true;
			// Its data was already there: nothing has just been downloaded.
			EXPECT_EQ(event.type, TorrentEventType::Log);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_TRUE(found);
}

TEST_F(TorrentManagerTest, AddOptionsStartATorrentPausedAndSequential)
{
	TorrentManager manager;
	TorrentAddOptions options;
	options.startPaused = true;
	options.sequential = true;
	ASSERT_TRUE(manager.addTorrent(writeTorrentFile().string(), (testDirectory / "downloads").string(), options));
	const auto flags = manager.getTorrentSnapshot().front().handle.flags();
	EXPECT_TRUE(flags & lt::torrent_flags::paused);
	EXPECT_FALSE(flags & lt::torrent_flags::auto_managed);
	EXPECT_TRUE(flags & lt::torrent_flags::sequential_download);
}

TEST_F(TorrentManagerTest, InspectsATorrentFileWithoutAddingIt)
{
	TorrentFileSummary summary;
	ASSERT_TRUE(TorrentManager::inspectTorrentFile(writeTorrentFile().string(), summary));
	EXPECT_EQ(summary.name, "fixture");
	EXPECT_EQ(summary.totalSize, 1);
	EXPECT_EQ(summary.fileCount, 1);

	const auto invalid = testDirectory / "invalid.torrent";
	std::ofstream(invalid) << "not a torrent";
	EXPECT_EQ(TorrentManager::inspectTorrentFile(invalid.string(), summary).code, ResultCode::InvalidInput);
}

TEST_F(TorrentManagerTest, EditsTheTrackerList)
{
	TorrentManager manager(TorrentManager::NetworkStart::Deferred);
	ASSERT_TRUE(manager.addTorrent(writeTorrentFile().string(), (testDirectory / "downloads").string()));
	const auto torrent = manager.getTorrentSnapshot().front();
	const std::string url = "udp://tracker.invalid:6969/announce";

	EXPECT_EQ(manager.addTracker(torrent.hash, "file:///etc/passwd").code, ResultCode::InvalidInput);
	EXPECT_EQ(manager.addTracker(torrent.hash, "http://").code, ResultCode::InvalidInput);
	EXPECT_EQ(manager.addTracker(torrent.hash, "http://a b/announce").code, ResultCode::InvalidInput);
	ASSERT_TRUE(manager.addTracker(torrent.hash, url));
	EXPECT_EQ(manager.addTracker(torrent.hash, url).code, ResultCode::Duplicate);
	ASSERT_EQ(torrent.handle.trackers().size(), 1U);

	ASSERT_TRUE(manager.removeTracker(torrent.hash, url));
	EXPECT_TRUE(torrent.handle.trackers().empty());
	EXPECT_EQ(manager.removeTracker(torrent.hash, url).code, ResultCode::NotFound);
}

TEST_F(TorrentManagerTest, SetsThePriorityOfEveryFile)
{
	TorrentManager manager(TorrentManager::NetworkStart::Deferred);
	ASSERT_TRUE(manager.addTorrent(writeTorrentFile().string(), (testDirectory / "downloads").string()));
	const auto torrent = manager.getTorrentSnapshot().front();
	ASSERT_TRUE(manager.setAllFilePriorities(torrent.hash, 0));
	bool applied = false;
	for (int attempt = 0; attempt < 200 && !applied; ++attempt)
	{
		const auto priorities = torrent.handle.get_file_priorities();
		applied = priorities.size() == 1 && priorities.front() == lt::dont_download;
		if (!applied)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_TRUE(applied);
	EXPECT_EQ(manager.setAllFilePriorities(torrent.hash, 8).code, ResultCode::InvalidInput);
}

TEST_F(TorrentManagerTest, OverviewDescribesThePiecesOfACompleteTorrent)
{
	TorrentManager manager;
	ASSERT_TRUE(manager.addTorrent(writeCompleteTorrent().string(), (testDirectory / "downloads").string()));
	ASSERT_TRUE(waitForSeeding(manager));
	const auto hash = manager.getTorrentSnapshot().front().hash;
	std::shared_ptr<const TorrentDetailsSnapshot> snapshot;
	for (int attempt = 0; attempt < 300 && !snapshot; ++attempt)
	{
		manager.requestDetailsRefresh(hash, TorrentDetailSection::Overview);
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		snapshot = manager.getDetailsSnapshot(hash, TorrentDetailSection::Overview);
	}
	ASSERT_TRUE(snapshot);
	ASSERT_EQ(snapshot->state, TorrentDetailState::Ready);
	EXPECT_EQ(snapshot->overview.pieceCount, 3);
	EXPECT_EQ(snapshot->overview.completedPieces, 3);
	ASSERT_FALSE(snapshot->overview.pieceMap.empty());
	EXPECT_TRUE(std::all_of(snapshot->overview.pieceMap.begin(), snapshot->overview.pieceMap.end(),
		[](std::uint8_t cell) { return cell == 255; }));
}

TEST_F(TorrentManagerTest, MovesDataWithoutReplacingExistingFiles)
{
	TorrentManager manager;
	ASSERT_TRUE(manager.addTorrent(writeCompleteTorrent().string(), (testDirectory / "downloads").string()));
	ASSERT_TRUE(waitForSeeding(manager));
	const auto hash = manager.getTorrentSnapshot().front().hash;
	const auto waitFor = [&manager](TorrentEventType type) {
		for (int attempt = 0; attempt < 500; ++attempt)
		{
			for (const auto &event : manager.drainEvents())
				if (event.type == type)
					return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return false;
	};

	const auto occupied = testDirectory / "occupied";
	std::filesystem::create_directories(occupied);
	std::ofstream(occupied / "payload.bin") << "precious";
	ASSERT_TRUE(manager.moveStorage(hash, occupied.string()));
	EXPECT_TRUE(waitFor(TorrentEventType::StorageMoveFailed));
	std::string kept;
	std::ifstream(occupied / "payload.bin") >> kept;
	EXPECT_EQ(kept, "precious");

	const auto free = testDirectory / "moved";
	ASSERT_TRUE(manager.moveStorage(hash, free.string()));
	EXPECT_TRUE(waitFor(TorrentEventType::StorageMoved));
	EXPECT_TRUE(std::filesystem::exists(free / "payload.bin"));
	EXPECT_FALSE(std::filesystem::exists(testDirectory / "downloads" / "payload.bin"));
}

TEST_F(TorrentManagerTest, SeedRatioLimitStopsATorrentOnlyOnce)
{
	PersistedTorrent saved;
	{
		TorrentManager manager;
		ASSERT_TRUE(manager.addTorrent(writeCompleteTorrent().string(), (testDirectory / "downloads").string()));
		ASSERT_TRUE(waitForSeeding(manager));
		saved = persist(manager).front();
	}
	auto params = lt::read_resume_data(saved.resumeData);
	params.total_downloaded = 1000;
	params.total_uploaded = 3000;
	saved.resumeData = lt::write_resume_data_buf(params);

	TorrentManager manager;
	EngineLimits limits;
	limits.seedRatioPercent = 200;
	manager.configureEngine(limits);
	manager.addTorrentsFromConfig({toConfig(saved)});
	const auto torrent = manager.getTorrentSnapshot().front();
	const auto isPaused = [&torrent] {
		return (torrent.handle.flags() & lt::torrent_flags::paused) != lt::torrent_flags_t{};
	};
	bool stopped = false;
	for (int attempt = 0; attempt < 500 && !stopped; ++attempt)
	{
		manager.refreshStatusCache();
		stopped = torrent.handle.status().is_finished && isPaused();
		if (!stopped)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	ASSERT_TRUE(stopped);
	const auto events = manager.drainEvents();
	EXPECT_TRUE(std::any_of(events.begin(), events.end(), [](const TorrentEvent &event) {
		return event.type == TorrentEventType::RatioReached;
	}));

	// Resuming it is a decision to go on seeding.
	ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::Resume));
	for (int attempt = 0; attempt < 10; ++attempt)
	{
		manager.refreshStatusCache();
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_FALSE(isPaused());
}

TEST_F(TorrentManagerTest, DeferredNetworkOpensNoSocketUntilStarted)
{
	TorrentManager manager(TorrentManager::NetworkStart::Deferred);
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_FALSE(manager.isNetworkActive());

	manager.startNetwork();
	for (int attempt = 0; attempt < 500 && !manager.isNetworkActive(); ++attempt)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_TRUE(manager.isNetworkActive());
}

TEST_F(TorrentManagerTest, PauseLeavesAutomaticQueueManagement)
{
	PersistedTorrent persisted;
	{
		TorrentManager manager;
		ASSERT_TRUE(manager.addTorrent(writeTorrentFile().string(), (testDirectory / "downloads").string()));
		const auto torrent = manager.getTorrentSnapshot().front();

		// libtorrent restarts a paused torrent by itself while it is auto-managed.
		ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::Pause));
		EXPECT_TRUE(torrent.handle.flags() & lt::torrent_flags::paused);
		EXPECT_FALSE(torrent.handle.flags() & lt::torrent_flags::auto_managed);

		ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::Resume));
		EXPECT_FALSE(torrent.handle.flags() & lt::torrent_flags::paused);
		EXPECT_TRUE(torrent.handle.flags() & lt::torrent_flags::auto_managed);

		ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::Pause));
		const auto saved = persist(manager);
		ASSERT_EQ(saved.size(), 1u);
		persisted = saved.front();
	}

	TorrentManager restored;
	restored.addTorrentsFromConfig({toConfig(persisted)});
	ASSERT_EQ(restored.getTorrentSnapshot().size(), 1u);
	const auto flags = restored.getTorrentSnapshot().front().handle.flags();
	EXPECT_TRUE(flags & lt::torrent_flags::paused);
	EXPECT_FALSE(flags & lt::torrent_flags::auto_managed);
}

TEST_F(TorrentManagerTest, CompleteTorrentSeedsAfterRestartWithoutItsSourceFile)
{
	const auto source = writeCompleteTorrent();
	PersistedTorrent persisted;
	{
		TorrentManager manager;
		ASSERT_TRUE(manager.addTorrent(source.string(), (testDirectory / "downloads").string()));
		ASSERT_TRUE(waitForSeeding(manager));
		const auto saved = persist(manager);
		ASSERT_EQ(saved.size(), 1u);
		persisted = saved.front();
	}
	std::filesystem::remove(source);

	TorrentManager restored;
	restored.addTorrentsFromConfig({toConfig(persisted)});
	ASSERT_EQ(restored.getTorrentSnapshot().size(), 1u);
	EXPECT_TRUE(restored.getTorrentSnapshot().front().handle.status().has_metadata);
	EXPECT_TRUE(waitForSeeding(restored));
}

TEST_F(TorrentManagerTest, LegacyResumeDataReloadsMetadataFromSourceFile)
{
	const auto source = writeCompleteTorrent();
	PersistedTorrent persisted;
	{
		TorrentManager manager;
		ASSERT_TRUE(manager.addTorrent(source.string(), (testDirectory / "downloads").string()));
		ASSERT_TRUE(waitForSeeding(manager));
		persisted = persist(manager).front();
	}
	auto params = lt::read_resume_data(persisted.resumeData);
	params.ti.reset();
	persisted.resumeData = lt::write_resume_data_buf(params);
	ASSERT_FALSE(lt::read_resume_data(persisted.resumeData).ti);

	TorrentManager restored;
	restored.addTorrentsFromConfig({toConfig(persisted)});
	ASSERT_EQ(restored.getTorrentSnapshot().size(), 1u);
	EXPECT_TRUE(restored.getTorrentSnapshot().front().handle.status().has_metadata);
	EXPECT_TRUE(waitForSeeding(restored));
}

TEST_F(TorrentManagerTest, TorrentsThatCannotBeRestoredStayPersisted)
{
	// A regular file in the path makes the destination impossible to create,
	// like a drive that is not mounted.
	const auto blocker = testDirectory / "missing-drive";
	std::ofstream(blocker) << "x";
	const TorrentConfigData unavailable{
		"magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567",
		(blocker / "downloads").string(), "", {}};

	TorrentManager manager;
	manager.addTorrentsFromConfig({unavailable});
	EXPECT_TRUE(manager.getTorrentSnapshot().empty());
	const auto saved = persist(manager);
	ASSERT_EQ(saved.size(), 1u);
	EXPECT_EQ(saved.front().magnetUri, unavailable.magnetUri);
	EXPECT_EQ(saved.front().savePath, unavailable.savePath);

	// Adding it again elsewhere replaces the kept entry, and removing it then
	// must not bring the old entry back.
	ASSERT_TRUE(manager.addMagnetTorrent(unavailable.magnetUri, (testDirectory / "downloads").string()));
	EXPECT_EQ(persist(manager).size(), 1u);
	ASSERT_TRUE(manager.removeTorrent(manager.getTorrentSnapshot().front().hash, TorrentRemovalMode::KeepAllFiles));
	EXPECT_TRUE(persist(manager).empty());
}

// Also guards the libtorrent ABI: with mismatched compile definitions, reading
// this alert goes past its end, which AddressSanitizer reports.
TEST_F(TorrentManagerTest, ReportsAddedTorrentEvent)
{
	TorrentManager manager;
	ASSERT_TRUE(manager.addTorrent(writeTorrentFile().string(), (testDirectory / "downloads").string()));
	bool found = false;
	for (int attempt = 0; attempt < 200 && !found; ++attempt)
	{
		const auto events = manager.drainEvents();
		found = std::any_of(events.begin(), events.end(), [](const TorrentEvent &event) {
			return event.message == "Torrent added: fixture";
		});
		if (!found)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_TRUE(found);
}

TEST_F(TorrentManagerTest, RecheckOfAPausedTorrentCompletesAndStaysPaused)
{
	TorrentManager manager;
	ASSERT_TRUE(manager.addTorrent(writeCompleteTorrent().string(), (testDirectory / "downloads").string()));
	ASSERT_TRUE(waitForSeeding(manager));
	const auto torrent = manager.getTorrentSnapshot().front();
	ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::Pause));
	// Damage the payload, so that only a real check can notice it.
	std::ofstream(testDirectory / "downloads" / "payload.bin", std::ios::binary) << std::string(100, 'y');
	ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::ForceRecheck));

	lt::torrent_status status;
	for (int attempt = 0; attempt < 500; ++attempt)
	{
		status = torrent.handle.status();
		if (status.state == lt::torrent_status::downloading && (status.flags & lt::torrent_flags::paused))
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_EQ(status.state, lt::torrent_status::downloading);
	EXPECT_LT(status.progress, 1.0f);
	EXPECT_TRUE(status.flags & lt::torrent_flags::paused);
	EXPECT_FALSE(status.flags & lt::torrent_flags::auto_managed);

	// Resuming during a check must not pause the torrent when it ends.
	ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::ForceRecheck));
	ASSERT_TRUE(manager.executeCommand(torrent.hash, TorrentCommand::Resume));
	for (int attempt = 0; attempt < 500 && torrent.handle.status().state != lt::torrent_status::downloading; ++attempt)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_FALSE(torrent.handle.flags() & (lt::torrent_flags::paused | lt::torrent_flags::stop_when_ready));
}

TEST_F(TorrentManagerTest, RestoredDuplicateReplacesTheEntryThatFailed)
{
	PersistedTorrent persisted;
	{
		TorrentManager manager;
		ASSERT_TRUE(manager.addTorrent(writeTorrentFile().string(), (testDirectory / "downloads").string()));
		persisted = persist(manager).front();
	}
	const auto blocker = testDirectory / "missing-drive";
	std::ofstream(blocker) << "x";
	const TorrentConfigData unavailable{persisted.magnetUri, (blocker / "downloads").string(), "", {}};

	TorrentManager manager;
	manager.addTorrentsFromConfig({unavailable, toConfig(persisted)});
	ASSERT_EQ(manager.getTorrentSnapshot().size(), 1u);
	EXPECT_EQ(persist(manager).size(), 1u);
	ASSERT_TRUE(manager.removeTorrent(manager.getTorrentSnapshot().front().hash, TorrentRemovalMode::KeepAllFiles));
	EXPECT_TRUE(persist(manager).empty());
}

TEST_F(TorrentManagerTest, PeriodicSnapshotsKeepUnchangedDataAndPickUpChanges)
{
	TorrentManager manager;
	const auto source = writeTorrentFile().string();
	const auto downloads = (testDirectory / "downloads").string();
	ASSERT_TRUE(manager.addTorrent(source, downloads));
	const auto hash = manager.getTorrentSnapshot().front().hash;
	ASSERT_TRUE(manager.executeCommand(hash, TorrentCommand::Pause));
	const auto snapshot = [&manager] {
		std::vector<ManagedTorrent> torrents;
		EXPECT_TRUE(manager.getPersistenceSnapshot(torrents, std::chrono::seconds(5), true));
		EXPECT_EQ(torrents.size(), 1u);
		return torrents.front().resumeData;
	};
	ASSERT_FALSE(snapshot().empty());
	const auto settled = snapshot();
	EXPECT_EQ(snapshot(), settled);
	EXPECT_TRUE(lt::read_resume_data(settled).flags & lt::torrent_flags::paused);

	ASSERT_TRUE(manager.executeCommand(hash, TorrentCommand::Resume));
	EXPECT_FALSE(lt::read_resume_data(snapshot()).flags & lt::torrent_flags::paused);

	// The same torrent added again must not inherit the previous data.
	ASSERT_TRUE(manager.removeTorrent(hash, TorrentRemovalMode::KeepAllFiles));
	const auto elsewhere = (testDirectory / "elsewhere").string();
	ASSERT_TRUE(manager.addTorrent(source, elsewhere));
	EXPECT_EQ(lt::read_resume_data(snapshot()).save_path, elsewhere);
}
