// Runs the whole application, apart from the pixels: the services, the
// controllers and the event loop, driven through the callbacks of the window.

#include <gtest/gtest.h>

#include "App.hpp"
#include "AppPaths.hpp"
#include "DialogService.hpp"
#include "MainWindowFactory.hpp"
#include "SlintAppController.hpp"
#include "SlintString.hpp"

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>

namespace
{
using SlintUi::toStdString;

// Answers as if the user had chosen these paths.
class ScriptedDialogService : public DialogService
{
public:
	DialogSelection openTorrentFile() override { return {DialogSelectionStatus::Selected, torrentFile, {}}; }
	DialogSelection selectDirectory() override { return {DialogSelectionStatus::Selected, directory, {}}; }

	std::filesystem::path torrentFile;
	std::filesystem::path directory;
};

// Runs the event loop until the condition holds.
bool waitFor(const std::function<bool()> &condition, std::chrono::seconds limit = std::chrono::seconds(20))
{
	bool met = false;
	const auto deadline = std::chrono::steady_clock::now() + limit;
	slint::Timer timer(std::chrono::milliseconds(10), [&] {
		met = condition();
		if (met || std::chrono::steady_clock::now() > deadline)
			slint::quit_event_loop();
	});
	slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
	return met;
}

class SlintAppTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		std::filesystem::create_directories(root / "config");
		std::filesystem::create_directories(root / "downloads");
		std::filesystem::create_directories(root / "moved");
		std::ofstream(root / "portable.mode") << "";
		Utils::AppPaths::resetPortableCache();
		Utils::AppPaths::setOverrideExecutableDirectory(root);
		ASSERT_EQ(Utils::AppPaths::configDirectory(), root / "config");
		// Nothing announces the test on the network.
		std::ofstream(root / "config" / "settings.json")
			<< R"({"version": 2, "settings": {"enable_dht": false, "enable_upnp": false, "enable_natpmp": false, "download_path": ")"
			<< (root / "downloads").generic_string() << R"("}})";

		// A torrent whose data is already there, so that it completes offline.
		std::ofstream(root / "downloads" / "payload.bin", std::ios::binary) << std::string(40000, 'x');
		lt::file_storage storage;
		lt::add_files(storage, (root / "downloads" / "payload.bin").string());
		lt::create_torrent creator(storage, 16384, lt::create_torrent::v1_only);
		lt::set_piece_hashes(creator, (root / "downloads").string());
		std::ofstream file(root / "payload.torrent", std::ios::binary);
		lt::bencode(std::ostream_iterator<char>(file), creator.generate());

		dialogs->torrentFile = root / "payload.torrent";
		dialogs->directory = root / "moved";
	}

	void TearDown() override
	{
		Utils::AppPaths::resetPortableCache();
		std::error_code error;
		std::filesystem::remove_all(root, error);
	}

	std::filesystem::path root = std::filesystem::temp_directory_path() / ("hypertube-slint-app-"
		+ std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::shared_ptr<ScriptedDialogService> dialogs = std::make_shared<ScriptedDialogService>();
};

// One run of the application.
struct Session
{
	explicit Session(std::shared_ptr<DialogService> dialogs)
	{
		EXPECT_TRUE(app.initialize());
		controller = std::make_unique<SlintAppController>(app, window, std::move(dialogs));
		controller->bind();
	}
	~Session()
	{
		EXPECT_TRUE(controller->stop());
		controller.reset();
		app.shutdown();
	}

	template <typename Store>
	const Store &get() const { return window->global<Store>(); }
	std::size_t rowCount() const { return get<TorrentStore>().get_rows()->row_count(); }

	App app;
	slint::ComponentHandle<MainWindow> window = SlintUi::createMainWindow();
	std::unique_ptr<SlintAppController> controller;
};

TEST_F(SlintAppTest, AddsControlsAndRemembersATorrent)
{
	{
		Session session(dialogs);
		session.controller->queueExternalItems({(root / "payload.torrent").string()});
		session.controller->start();
		const auto &dialog = session.get<DialogStore>();
		const auto &torrents = session.get<TorrentStore>();
		const auto &details = session.get<DetailsStore>();

		// A file opened from the system waits for a confirmation.
		ASSERT_EQ(dialog.get_open(), DialogKind::AddTorrent);
		ASSERT_TRUE(waitFor([&] { return !dialog.get_summary().empty(); }));
		EXPECT_TRUE(toStdString(dialog.get_summary()).starts_with("payload.bin"));
		EXPECT_EQ(session.rowCount(), 0U);
		dialog.invoke_confirm_add();
		ASSERT_TRUE(waitFor([&] { return session.rowCount() == 1; }));
		EXPECT_EQ(dialog.get_open(), DialogKind::None);
		EXPECT_TRUE(session.get<ToastStore>().get_visible());

		ASSERT_TRUE(waitFor([&] { return torrents.get_rows()->row_data(0)->state == TorrentState::Seeding; }));
		torrents.invoke_select(torrents.get_rows()->row_data(0)->id, false, false);
		EXPECT_EQ(details.get_state(), LoadState::Ready);
		ASSERT_TRUE(waitFor([&] { return !details.get_summary().pieces_label.empty(); }));
		for (const auto tab : {DetailsTab::Files, DetailsTab::Peers, DetailsTab::Trackers, DetailsTab::Settings})
		{
			details.invoke_select_tab(tab);
			EXPECT_TRUE(waitFor([&] { return details.get_state() != LoadState::Loading; })) << static_cast<int>(tab);
			EXPECT_NE(details.get_state(), LoadState::Failed) << static_cast<int>(tab);
		}
		EXPECT_EQ(details.get_files()->row_count(), 1U);

		torrents.invoke_toggle_selection();
		ASSERT_TRUE(waitFor([&] { return torrents.get_selected_paused(); }));

		// The native picker answers from another thread.
		torrents.invoke_move_data();
		ASSERT_EQ(dialog.get_open(), DialogKind::MoveData);
		dialog.invoke_browse_directory();
		ASSERT_TRUE(waitFor([&] { return toStdString(dialog.get_directory()) == (root / "moved").string(); }));
		dialog.invoke_confirm_move();
		EXPECT_EQ(dialog.get_open(), DialogKind::None);
		ASSERT_TRUE(waitFor([&] { return std::filesystem::exists(root / "moved" / "payload.bin"); }));
		ASSERT_TRUE(waitFor([&] {
			return toStdString(details.get_summary().save_path) == (root / "moved").string();
		}));
	}

	// Everything is back after a restart.
	Session session(dialogs);
	session.controller->start();
	const auto &torrents = session.get<TorrentStore>();
	ASSERT_TRUE(waitFor([&] { return session.rowCount() == 1; }));
	EXPECT_TRUE(waitFor([&] { return toStdString(torrents.get_rows()->row_data(0)->name) == "payload.bin"; }));
	EXPECT_EQ(session.get<DetailsStore>().get_tab(), DetailsTab::Settings);
	torrents.invoke_select(torrents.get_rows()->row_data(0)->id, false, false);
	EXPECT_TRUE(waitFor([&] { return torrents.get_selected_paused(); }));
	EXPECT_EQ(toStdString(session.get<DetailsStore>().get_summary().save_path), (root / "moved").string());

	torrents.invoke_remove();
	ASSERT_EQ(session.get<DialogStore>().get_open(), DialogKind::RemoveTorrents);
	session.get<DialogStore>().invoke_confirm_remove(RemovalMode::KeepFiles);
	EXPECT_TRUE(waitFor([&] { return session.rowCount() == 0; }));
	EXPECT_TRUE(std::filesystem::exists(root / "moved" / "payload.bin"));
}

TEST_F(SlintAppTest, SavesThePreferencesAndTheLayout)
{
	{
		Session session(dialogs);
		session.controller->start();
		const auto &preferences = session.get<PreferencesStore>();
		const auto &shell = session.get<AppState>();
		shell.invoke_navigate(AppTab::Preferences);
		preferences.invoke_change_theme(Theme::Nord);
		preferences.set_download_limit("2 MB/s");
		preferences.set_max_downloads("7");
		preferences.invoke_add_profile();
		ASSERT_GE(preferences.get_profiles()->row_count(), 1U);
		// The native picker chooses the folder.
		std::filesystem::create_directories(root / "watched");
		dialogs->directory = root / "watched";
		preferences.invoke_add_folder();
		ASSERT_TRUE(waitFor([&] { return preferences.get_folders()->row_count() == 1; }));
		EXPECT_TRUE(preferences.get_dirty());
		preferences.invoke_save();
		ASSERT_TRUE(waitFor([&] { return !preferences.get_saving() && !preferences.get_dirty(); }))
			<< toStdString(preferences.get_message());

		// The folder is watched without a restart.
		std::filesystem::copy_file(root / "payload.torrent", root / "watched" / "payload.torrent");
		EXPECT_TRUE(waitFor([&] { return session.app.torrentManager().getTorrentSnapshot().size() == 1; }));
		shell.set_details_height(333);
		shell.invoke_layout_changed();
	}

	Session session(dialogs);
	session.controller->start();
	const auto &preferences = session.get<PreferencesStore>();
	EXPECT_EQ(toStdString(preferences.get_download_limit()), "2 MB/s");
	EXPECT_EQ(toStdString(preferences.get_max_downloads()), "7");
	EXPECT_GE(preferences.get_profiles()->row_count(), 1U);
	EXPECT_EQ(preferences.get_folders()->row_count(), 1U);
	EXPECT_EQ(session.get<Tokens>().get_theme(), Theme::Nord);
	EXPECT_EQ(session.get<AppState>().get_active_tab(), AppTab::Preferences);
	EXPECT_EQ(session.get<AppState>().get_details_height(), 333);
}
} // namespace
