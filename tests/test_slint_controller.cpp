#include <gtest/gtest.h>

#include "ConfigManager.hpp"
#include "DetailsModelAdapter.hpp"
#include "DialogService.hpp"
#include "SlintControllerFacades.hpp"
#include "SlintRefreshCoordinators.hpp"
#include "presentation/TorrentAddController.hpp"
#include "SearchEngine.hpp"
#include "SlintRefreshCoordinators.hpp"
#include "SlintControllerFacades.hpp"
#include "TorrentManager.hpp"
#include "presentation/PreferencesController.hpp"
#include "presentation/UiStateController.hpp"
#include "presentation/TorrentListPresenter.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace
{
TEST(SlintControllerTest, RowCallbackSelectsTorrentAndPublishesDetails)
{
	const auto directory = std::filesystem::temp_directory_path() / ("hypertube-slint-controller-"
		+ std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(directory / "downloads");
	const auto torrentPath = directory / "fixture.torrent";
	std::string content = "d4:infod6:lengthi1e4:name7:fixture12:piece lengthi16384e6:pieces20:";
	content.append(20, '\0');
	content += "ee";
	{
		std::ofstream file(torrentPath, std::ios::binary);
		file.write(content.data(), static_cast<std::streamsize>(content.size()));
	}

	TorrentManager manager;
	manager.setCacheRefreshInterval(0);
	ASSERT_TRUE(manager.addTorrent(torrentPath.string(), (directory / "downloads").string()));
	const auto hash = manager.getTorrentSnapshot().front().hash;
	for (int attempt = 0; attempt < 100 && !manager.getCachedStatus(hash); ++attempt)
	{
		manager.requestStatusRefresh();
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	ASSERT_TRUE(manager.getCachedStatus(hash));

	Presentation::TorrentListPresenter torrentPresenter(manager);
	Utils::SystemUtils::SystemOpener opener;
	Presentation::TorrentDetailsPresenter detailsPresenter(manager, opener);
	auto visibleRows = torrentPresenter.buildRows();
	ASSERT_EQ(visibleRows.size(), 1U);
	const std::string expectedId = visibleRows.front().id;
	auto window = MainWindow::create();
	DetailsModelAdapter detailsModel;
	int selectedTab = 0;
	SlintUi::DetailsRefreshCoordinator coordinator(torrentPresenter, detailsPresenter, detailsModel,
		*window, selectedTab, visibleRows);
	window->on_select_torrent([&](const slint::SharedString &sharedId, bool, bool)
	{
		const std::string id(sharedId.begin(), sharedId.end());
		torrentPresenter.setSelectedId(id);
		coordinator.reset();
		coordinator.refresh(AppTab::Torrents);
	});

	window->invoke_select_torrent(slint::SharedString(expectedId), false, false);
	EXPECT_EQ(torrentPresenter.selectedId(), expectedId);
	const auto selectedId = window->get_selected_torrent_id();
	const auto selectedName = window->get_selected_torrent_name();
	const auto detailsMessage = window->get_details_message();
	EXPECT_EQ(std::string(selectedId.begin(), selectedId.end()), expectedId);
	EXPECT_EQ(std::string(selectedName.begin(), selectedName.end()), "fixture");
	EXPECT_EQ(std::string(detailsMessage.begin(), detailsMessage.end()), "General");

	std::error_code error;
	std::filesystem::remove_all(directory, error);
}

std::string text(const slint::SharedString &value)
{
	return std::string(value.begin(), value.end());
}

// A running coordinator with one selected torrent.
struct DetailsFixture
{
	DetailsFixture()
	{
		std::filesystem::create_directories(directory / "downloads");
		std::string content = "d4:infod6:lengthi1e4:name7:fixture12:piece lengthi16384e6:pieces20:";
		content.append(20, '\0');
		content += "ee";
		{
			std::ofstream file(directory / "fixture.torrent", std::ios::binary);
			file.write(content.data(), static_cast<std::streamsize>(content.size()));
		}
		EXPECT_TRUE(manager.addTorrent((directory / "fixture.torrent").string(), (directory / "downloads").string()));
		manager.refreshStatusCache();
		rows = torrentPresenter.buildRows();
		torrentPresenter.setSelectedId(rows.front().id);
		coordinator.refresh(AppTab::Torrents);
	}
	~DetailsFixture()
	{
		std::error_code error;
		std::filesystem::remove_all(directory, error);
	}
	void waitForNextRefresh()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(550));
		coordinator.refresh(AppTab::Torrents);
	}

	std::filesystem::path directory = std::filesystem::temp_directory_path() / ("hypertube-slint-details-"
		+ std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	TorrentManager manager;
	Presentation::TorrentListPresenter torrentPresenter{manager};
	Utils::SystemUtils::SystemOpener opener;
	Presentation::TorrentDetailsPresenter detailsPresenter{manager, opener};
	std::vector<Presentation::TorrentRowDto> rows;
	slint::ComponentHandle<MainWindow> window = MainWindow::create();
	DetailsModelAdapter detailsModel;
	int selectedTab = 4;
	SlintUi::DetailsRefreshCoordinator coordinator{torrentPresenter, detailsPresenter, detailsModel,
		*window, selectedTab, rows};
	SlintUi::DetailsUiController controller{detailsPresenter, *window,
		[this] { coordinator.refresh(AppTab::Torrents); }, selectedTab, [this] { coordinator.reset(); }, {},
		[this](Presentation::UiNotification notification) { notifications.push_back(std::move(notification)); }};
	std::vector<Presentation::UiNotification> notifications;
};

TEST(SlintControllerTest, RefreshKeepsTheSpeedLimitBeingTyped)
{
	DetailsFixture fixture;
	fixture.window->set_selected_download_limit(slint::SharedString("1234"));
	fixture.waitForNextRefresh();
	EXPECT_EQ(text(fixture.window->get_selected_download_limit()), "1234");

	// A limit changed elsewhere is still shown.
	ASSERT_TRUE(fixture.detailsPresenter.setSpeedLimits(5000, 0));
	fixture.waitForNextRefresh();
	EXPECT_EQ(text(fixture.window->get_selected_download_limit()), "5000");
}

TEST(SlintControllerTest, ActionResultsAreNotificationsAndLeavePageStateAlone)
{
	DetailsFixture fixture;
	const auto pageState = text(fixture.window->get_details_message());
	fixture.controller.setSpeedLimits("not a number", "0");
	ASSERT_EQ(fixture.notifications.size(), 1U);
	EXPECT_EQ(fixture.notifications.back().severity, Presentation::NotificationSeverity::Error);
	EXPECT_FALSE(fixture.notifications.back().message.empty());
	EXPECT_EQ(text(fixture.window->get_details_message()), pageState);

	auto categories = std::make_shared<slint::VectorModel<CategoryRow>>();
	SlintModelAdapter model;
	bool dirty = true;
	SlintUi::TorrentRefreshCoordinator torrents(fixture.manager, fixture.torrentPresenter, model, categories,
		*fixture.window, dirty, fixture.rows);
	std::string pendingRemove = fixture.rows.front().id;
	std::vector<std::string> pendingRemoveIds;
	auto sort = Presentation::TorrentSortField::Queue;
	bool ascending = true;
	SlintUi::TorrentUiController controller(fixture.torrentPresenter, *fixture.window, fixture.detailsPresenter,
		[&] { torrents.refresh(AppTab::Torrents); }, {}, sort, ascending, dirty, pendingRemove, pendingRemoveIds,
		[&](Presentation::UiNotification notification) { fixture.notifications.push_back(std::move(notification)); });
	controller.confirmRemove(RemovalMode::KeepFiles);
	ASSERT_EQ(fixture.notifications.size(), 2U);
	EXPECT_EQ(fixture.notifications.back().severity, Presentation::NotificationSeverity::Success);
}

struct ModelChanges : slint::private_api::ModelChangeListener
{
	void row_added(size_t, size_t count) override { added += count; }
	void row_removed(size_t, size_t count) override { removed += count; }
	void row_changed(size_t) override { ++changed; }
	void reset() override { ++resets; }

	std::size_t added = 0, removed = 0, changed = 0, resets = 0;
};

TEST(SlintControllerTest, StatusRefreshLeavesUnchangedCategoriesAlone)
{
	DetailsFixture fixture;
	auto categories = std::make_shared<slint::VectorModel<CategoryRow>>();
	SlintModelAdapter model;
	bool dirty = false;
	SlintUi::TorrentRefreshCoordinator torrents(fixture.manager, fixture.torrentPresenter, model, categories,
		*fixture.window, dirty, fixture.rows);
	torrents.refresh(AppTab::Torrents);
	ASSERT_EQ(categories->row_count(), 7U);

	// A new status revision with the same content must not touch the model:
	// each notification redraws the window.
	const auto changes = std::make_shared<ModelChanges>();
	categories->attach_peer(changes);
	dirty = true;
	torrents.refresh(AppTab::Torrents);
	EXPECT_EQ(changes->added + changes->removed + changes->changed + changes->resets, 0U);

	// A different count updates its own row only.
	const auto expected = *categories->row_data(0);
	auto outdated = expected;
	outdated.count += 1;
	categories->set_row_data(0, outdated);
	changes->changed = 0;
	dirty = true;
	torrents.refresh(AppTab::Torrents);
	EXPECT_EQ(changes->changed, 1U);
	EXPECT_EQ(changes->added + changes->removed + changes->resets, 0U);
	EXPECT_EQ(*categories->row_data(0), expected);
}

class UnusedDialogService : public DialogService
{
public:
	DialogSelection openTorrentFile() override { return {}; }
	DialogSelection selectDirectory() override { return {}; }
};

TEST(SlintControllerTest, ExternalItemsWaitForConfirmationInTheAddDialog)
{
	App app;
	auto window = MainWindow::create();
	TorrentAddController addController;
	Presentation::PreferencesController preferences(app.torrentManager(), app.searchEngine(), app.settingsConfigManager());
	Presentation::SearchPresenter search(app.searchEngine());
	UnusedDialogService dialogs;
	SlintUi::DialogCoordinator coordinator(app, addController, preferences, search, dialogs, *window, [] {}, {});

	const std::string magnet = "magnet:?xt=urn:btih:1111222233334444555566667777888899990000";
	coordinator.openExternalItem(magnet);
	EXPECT_TRUE(window->get_add_dialog_open());
	EXPECT_EQ(text(window->get_add_magnet_uri()), magnet);
	EXPECT_TRUE(text(window->get_add_file_path()).empty());

	coordinator.openExternalItem("/tmp/file.torrent");
	EXPECT_EQ(text(window->get_add_file_path()), "/tmp/file.torrent");
	EXPECT_TRUE(text(window->get_add_magnet_uri()).empty());
	EXPECT_TRUE(app.torrentManager().getTorrentSnapshot().empty());
}

TEST(SlintControllerTest, ProxyTestSkipsTorznabValidation)
{
	TorrentManager torrentManager;
	SearchEngine searchEngine;
	ConfigManager configManager;
	Presentation::PreferencesController preferences(torrentManager, searchEngine, configManager);
	Presentation::UiStateController uiState(preferences, {});
	auto window = MainWindow::create();
	SlintUi::PreferencesUiController controller(preferences, uiState, *window, [] {
		return Presentation::UiStateSnapshot();
	});

	window->set_preference_download_limit(slint::SharedString("0"));
	window->set_preference_upload_limit(slint::SharedString("0"));
	window->set_preference_torznab_enabled(true);
	window->set_preference_torznab_url(slint::SharedString("not-a-url"));
	window->set_preference_proxy_enabled(true);
	window->set_preference_proxy_type(slint::SharedString("http"));
	window->set_preference_proxy_host(slint::SharedString("127.0.0.1"));
	window->set_preference_proxy_port(slint::SharedString("1"));

	controller.testProxyConnection();

	EXPECT_TRUE(window->get_preference_test_running());
	const auto stateMessage = window->get_preferences_state_message();
	EXPECT_EQ(std::string(stateMessage.begin(), stateMessage.end()), "Testing proxy connection...");

	controller.cancelConnectionTest();
	preferences.waitForConnectionTest();
}
} // namespace
