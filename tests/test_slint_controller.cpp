#include <gtest/gtest.h>

#include "ConfigManager.hpp"
#include "DetailsModelAdapter.hpp"
#include "DialogCoordinator.hpp"
#include "DialogService.hpp"
#include "MainWindowFactory.hpp"
#include "PreferencesUiController.hpp"
#include "SearchEngine.hpp"
#include "SlintControllerFacades.hpp"
#include "SlintModelAdapter.hpp"
#include "SlintRefreshCoordinators.hpp"
#include "SlintString.hpp"
#include "TorrentManager.hpp"
#include "presentation/PreferencesController.hpp"
#include "presentation/TorrentDetailsPresenter.hpp"
#include "presentation/TorrentListPresenter.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
std::string text(const slint::SharedString &value)
{
	return SlintUi::toStdString(value);
}

slint::SharedString shared(const std::string &value)
{
	return SlintUi::toSharedString(value);
}

class UnusedDialogService : public DialogService
{
public:
	DialogSelection openTorrentFile() override { return {}; }
	DialogSelection selectDirectory() override { return {}; }
};

// Two torrents in a list, and the controllers that act on them.
class SlintControllerTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		std::filesystem::create_directories(directory / "downloads");
		for (const std::string name : {"alpha", "bravo"})
			ASSERT_TRUE(manager.addTorrent(writeTorrent(name).string(), (directory / "downloads").string()));
		manager.refreshStatusCache();
		presenter.setSort(Presentation::TorrentSortField::Name, true);
		showAll();
	}

	void TearDown() override
	{
		std::error_code error;
		std::filesystem::remove_all(directory, error);
	}

	std::filesystem::path writeTorrent(const std::string &name) const
	{
		const auto path = directory / (name + ".torrent");
		std::string content = "d4:infod6:lengthi1e4:name" + std::to_string(name.size()) + ":" + name
			+ "12:piece lengthi16384e6:pieces20:";
		content.append(20, '\0');
		content += "ee";
		std::ofstream file(path, std::ios::binary);
		file.write(content.data(), static_cast<std::streamsize>(content.size()));
		return path;
	}

	void showAll()
	{
		list.invalidate();
		list.refresh(AppTab::Torrents);
		details.invalidate();
		details.refresh(AppTab::Torrents);
	}

	std::string idAt(std::size_t row) const
	{
		return text(torrentStore().get_rows()->row_data(row)->id);
	}

	const TorrentStore &torrentStore() const { return window->global<TorrentStore>(); }
	const DetailsStore &detailsStore() const { return window->global<DetailsStore>(); }
	const DialogStore &dialogStore() const { return window->global<DialogStore>(); }

	std::filesystem::path directory = std::filesystem::temp_directory_path() / ("hypertube-slint-controller-"
		+ std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	TorrentManager manager;
	Presentation::TorrentListPresenter presenter{manager};
	Utils::SystemUtils::SystemOpener opener;
	Presentation::TorrentDetailsPresenter detailsPresenter{manager, opener};
	slint::ComponentHandle<MainWindow> window = SlintUi::createMainWindow();
	SlintModelAdapter rowsModel;
	DetailsModelAdapter detailsModel;
	SlintUi::TorrentRefreshCoordinator list{manager, presenter, rowsModel, *window};
	SlintUi::DetailsRefreshCoordinator details{presenter, detailsPresenter, detailsModel, *window};
	std::vector<Presentation::UiNotification> notifications;
	SlintUi::Notify notify = [this](Presentation::UiNotification notification) {
		notifications.push_back(std::move(notification));
	};
	int layoutChanges = 0;
	SlintUi::TorrentUiController torrents{presenter, detailsPresenter, *window, [this] { showAll(); },
		[this] { ++layoutChanges; }, notify};
	SlintUi::DetailsUiController detailsController{detailsPresenter, *window, [this] { showAll(); },
		[this] { ++layoutChanges; }, notify};
};

TEST_F(SlintControllerTest, SelectingARowPublishesItsDetails)
{
	ASSERT_EQ(torrentStore().get_rows()->row_count(), 2U);
	EXPECT_EQ(detailsStore().get_state(), LoadState::Empty);

	const std::string id = idAt(0);
	torrents.select(id, false, false);

	EXPECT_EQ(text(torrentStore().get_selected_id()), id);
	EXPECT_EQ(torrentStore().get_selected_count(), 1);
	EXPECT_EQ(text(detailsStore().get_summary().id), id);
	EXPECT_EQ(text(detailsStore().get_summary().name), "alpha");
	EXPECT_EQ(detailsStore().get_state(), LoadState::Ready);

	torrents.clearSelection();
	EXPECT_EQ(torrentStore().get_selected_count(), 0);
	EXPECT_EQ(detailsStore().get_state(), LoadState::Empty);
}

TEST_F(SlintControllerTest, KeyboardNavigationRevealsTheSelectedRow)
{
	torrents.moveSelection(1, false);
	EXPECT_EQ(text(torrentStore().get_selected_id()), idAt(0));
	const int request = torrentStore().get_reveal_request();
	torrents.moveSelection(1, true);
	EXPECT_EQ(text(torrentStore().get_selected_id()), idAt(1));
	EXPECT_EQ(torrentStore().get_selected_count(), 2);
	EXPECT_EQ(torrentStore().get_reveal_row(), 1);
	EXPECT_NE(torrentStore().get_reveal_request(), request);
}

TEST_F(SlintControllerTest, SortingAgainReversesTheOrderAndIsRemembered)
{
	const std::string first = idAt(0);
	torrents.sortBy(TorrentSort::Name);
	EXPECT_FALSE(torrentStore().get_sort_ascending());
	EXPECT_EQ(idAt(1), first);
	EXPECT_EQ(layoutChanges, 1);

	// Restoring a saved order must not save it again.
	torrents.restoreSort(static_cast<int>(TorrentSort::Name), true);
	EXPECT_TRUE(torrentStore().get_sort_ascending());
	EXPECT_EQ(layoutChanges, 1);
}

TEST_F(SlintControllerTest, RefreshKeepsTheSpeedLimitBeingTyped)
{
	torrents.select(idAt(0), false, false);
	detailsStore().set_download_limit(shared("1234"));
	showAll();
	EXPECT_EQ(text(detailsStore().get_download_limit()), "1234");

	// A limit changed elsewhere is still shown.
	ASSERT_TRUE(detailsPresenter.setSpeedLimits(5000, 0));
	showAll();
	EXPECT_EQ(text(detailsStore().get_download_limit()), "5000 B/s");
}

TEST_F(SlintControllerTest, FailuresNameTheTorrentsEvenOnceRemoved)
{
	// A folder that is not empty cannot be deleted like a file.
	for (const char *name : {"alpha", "bravo"})
	{
		const auto source = directory / (std::string(name) + ".torrent");
		std::filesystem::remove(source);
		std::filesystem::create_directories(source / "inside");
	}
	torrents.selectAll();
	ASSERT_EQ(torrentStore().get_selected_count(), 2);
	torrents.askRemove();
	torrents.confirmRemove(RemovalMode::DeleteSource);

	EXPECT_EQ(torrentStore().get_rows()->row_count(), 0U);
	ASSERT_FALSE(notifications.empty());
	const std::string &message = notifications.back().message;
	EXPECT_NE(message.find("alpha: "), std::string::npos) << message;
	EXPECT_NE(message.find("bravo: "), std::string::npos) << message;
}

TEST_F(SlintControllerTest, FilteringDeselectsTheTorrentsItHides)
{
	torrents.selectAll();
	ASSERT_EQ(torrentStore().get_selected_count(), 2);
	torrents.setTextFilter("alpha");
	EXPECT_EQ(torrentStore().get_selected_count(), 1);
	EXPECT_EQ(text(detailsStore().get_summary().name), "alpha");

	torrents.setTextFilter("nothing matches");
	EXPECT_EQ(torrentStore().get_selected_count(), 0);
	EXPECT_EQ(detailsStore().get_state(), LoadState::Empty);
}

TEST_F(SlintControllerTest, InvalidLimitIsReportedNextToItsField)
{
	torrents.select(idAt(0), false, false);
	const auto state = detailsStore().get_state();
	detailsController.applyLimits("not a number", "0");
	EXPECT_FALSE(text(detailsStore().get_download_limit_error()).empty());
	EXPECT_TRUE(text(detailsStore().get_upload_limit_error()).empty());
	EXPECT_EQ(detailsStore().get_state(), state);

	detailsController.applyLimits("2 MB/s", "0");
	EXPECT_TRUE(text(detailsStore().get_download_limit_error()).empty());
	ASSERT_TRUE(detailsPresenter.buildSettings());
	EXPECT_EQ(detailsPresenter.buildSettings()->downloadLimitBytes, 2 * 1024 * 1024);
}

TEST_F(SlintControllerTest, RemovalAppliesToTheTorrentsNamedByTheDialog)
{
	const std::string removed = idAt(0);
	const std::string kept = idAt(1);
	torrents.select(removed, false, false);
	torrents.askRemove();
	EXPECT_EQ(dialogStore().get_open(), DialogKind::RemoveTorrents);
	EXPECT_EQ(text(dialogStore().get_subject()), "alpha");

	// The selection may change while the dialog is open.
	torrents.select(kept, false, false);
	torrents.confirmRemove(RemovalMode::KeepFiles);
	EXPECT_EQ(dialogStore().get_open(), DialogKind::None);
	ASSERT_EQ(notifications.size(), 1U);
	EXPECT_EQ(notifications.back().severity, Presentation::NotificationSeverity::Success);
	ASSERT_EQ(torrentStore().get_rows()->row_count(), 1U);
	EXPECT_EQ(idAt(0), kept);
}

TEST_F(SlintControllerTest, FailedMoveKeepsTheDialogOpen)
{
	torrents.select(idAt(0), false, false);
	torrents.askMove();
	EXPECT_EQ(dialogStore().get_open(), DialogKind::MoveData);
	EXPECT_EQ(text(dialogStore().get_directory()), (directory / "downloads").string());

	dialogStore().set_directory(slint::SharedString());
	torrents.confirmMove();
	EXPECT_EQ(dialogStore().get_open(), DialogKind::MoveData);
	EXPECT_EQ(dialogStore().get_message_level(), NoticeLevel::Error);
	EXPECT_FALSE(text(dialogStore().get_message()).empty());
	EXPECT_TRUE(notifications.empty());
}

struct ModelListener : slint::private_api::ModelChangeListener
{
	void row_added(size_t, size_t count) override { added += count; }
	void row_removed(size_t, size_t count) override { removed += count; }
	void row_changed(size_t) override { ++changed; }
	void reset() override { ++resets; }

	std::size_t added = 0, removed = 0, changed = 0, resets = 0;
};

TEST_F(SlintControllerTest, StatusRefreshLeavesUnchangedCategoriesAlone)
{
	const auto categories = list.categories();
	ASSERT_EQ(categories->row_count(), 8U);

	// A new status revision with the same content must not touch the model:
	// each notification redraws the window.
	const auto changes = std::make_shared<ModelListener>();
	categories->attach_peer(changes);
	list.invalidate();
	list.refresh(AppTab::Torrents);
	EXPECT_EQ(changes->added + changes->removed + changes->changed + changes->resets, 0U);

	// A different count updates its own row only.
	const auto expected = *categories->row_data(0);
	auto outdated = expected;
	outdated.count += 1;
	categories->set_row_data(0, outdated);
	changes->changed = 0;
	list.invalidate();
	list.refresh(AppTab::Torrents);
	EXPECT_EQ(changes->changed, 1U);
	EXPECT_EQ(changes->added + changes->removed + changes->resets, 0U);
	EXPECT_EQ(*categories->row_data(0), expected);
}

class SlintDialogTest : public SlintControllerTest
{
protected:
	SlintUi::AliveFlag alive = std::make_shared<bool>(true);
	SlintUi::NativePicker picker{std::make_shared<UnusedDialogService>(), alive};
	SlintUi::DialogCoordinator dialogs{manager, picker, *window, alive,
		[this] { return (directory / "downloads").string(); }, [this] { showAll(); }, notify};
};

TEST_F(SlintDialogTest, ExternalItemsWaitForConfirmation)
{
	const std::string magnet = "magnet:?xt=urn:btih:1111222233334444555566667777888899990000&dn=Sample";
	dialogs.openAdd(magnet);
	EXPECT_TRUE(dialogs.isOpen());
	EXPECT_EQ(dialogStore().get_open(), DialogKind::AddTorrent);
	EXPECT_EQ(text(dialogStore().get_source()), magnet);
	EXPECT_EQ(text(dialogStore().get_summary()), "Sample");
	EXPECT_EQ(text(dialogStore().get_directory()), (directory / "downloads").string());
	EXPECT_EQ(manager.getTorrentSnapshot().size(), 2U);

	dialogs.close();
	EXPECT_FALSE(dialogs.isOpen());
	EXPECT_EQ(manager.getTorrentSnapshot().size(), 2U);
}

TEST_F(SlintDialogTest, AddingReportsProblemsInTheDialog)
{
	dialogs.openAdd({});
	dialogs.confirmAdd();
	EXPECT_TRUE(dialogs.isOpen());
	EXPECT_EQ(dialogStore().get_message_level(), NoticeLevel::Error);

	// Already in the list.
	dialogStore().set_source(shared((directory / "alpha.torrent").string()));
	dialogs.confirmAdd();
	EXPECT_TRUE(dialogs.isOpen());
	EXPECT_FALSE(text(dialogStore().get_message()).empty());
	EXPECT_TRUE(notifications.empty());

	dialogStore().set_source(shared(writeTorrent("charlie").string()));
	dialogStore().set_start_paused(true);
	dialogs.confirmAdd();
	EXPECT_FALSE(dialogs.isOpen());
	ASSERT_EQ(notifications.size(), 1U);
	EXPECT_EQ(manager.getTorrentSnapshot().size(), 3U);
}

class SlintPreferencesTest : public ::testing::Test
{
protected:
	const PreferencesStore &store() const { return window->global<PreferencesStore>(); }

	TorrentManager torrentManager;
	SearchEngine searchEngine;
	ConfigManager configManager;
	Presentation::PreferencesController preferences{torrentManager, searchEngine, configManager};
	slint::ComponentHandle<MainWindow> window = SlintUi::createMainWindow();
	SlintUi::AliveFlag alive = std::make_shared<bool>(true);
	SlintUi::NativePicker picker{std::make_shared<UnusedDialogService>(), alive};
	SlintUi::PreferencesUiController controller{preferences, picker, *window};
};

TEST_F(SlintPreferencesTest, ProxyTestSkipsTorznabValidation)
{
	controller.load();
	store().set_torznab_enabled(true);
	store().set_torznab_url(shared("not-a-url"));
	store().set_proxy_enabled(true);
	store().set_proxy_host(shared("127.0.0.1"));
	store().set_proxy_port(shared("1"));

	controller.testProxy();
	EXPECT_TRUE(store().get_testing());
	EXPECT_TRUE(text(store().get_torznab_url_error()).empty());
	EXPECT_EQ(text(store().get_message()), "Testing the proxy…");

	controller.cancelTest();
	for (int attempt = 0; attempt < 500 && store().get_testing(); ++attempt)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		controller.poll();
	}
	EXPECT_FALSE(store().get_testing());
	EXPECT_FALSE(text(store().get_message()).empty());
}

TEST_F(SlintPreferencesTest, InvalidFieldsAreReportedInPlaceAndNotSaved)
{
	controller.load();
	const auto previous = text(store().get_listen_port());
	store().set_listen_port(shared("70000"));
	store().set_download_limit(shared("fast"));
	store().set_dirty(true);
	controller.save();
	EXPECT_FALSE(text(store().get_listen_port_error()).empty());
	EXPECT_FALSE(text(store().get_download_limit_error()).empty());
	EXPECT_TRUE(text(store().get_upload_limit_error()).empty());
	EXPECT_TRUE(store().get_dirty());
	EXPECT_FALSE(store().get_saving());

	controller.discard();
	EXPECT_EQ(text(store().get_listen_port()), previous);
	EXPECT_TRUE(text(store().get_listen_port_error()).empty());
	EXPECT_FALSE(store().get_dirty());
}

double linear(std::uint8_t channel)
{
	const double value = channel / 255.0;
	return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double luminance(const slint::Color &color)
{
	return 0.2126 * linear(color.red()) + 0.7152 * linear(color.green()) + 0.0722 * linear(color.blue());
}

double contrast(const slint::Color &first, const slint::Color &second)
{
	const double one = luminance(first);
	const double other = luminance(second);
	return (std::max(one, other) + 0.05) / (std::min(one, other) + 0.05);
}

TEST(ThemeTest, EveryThemeMeetsTheContrastOfWcagAa)
{
	const auto window = SlintUi::createMainWindow();
	const auto &tokens = window->global<Tokens>();
	struct NamedTheme
	{
		const char *name;
		Theme theme;
		bool systemDark;
	};
	for (const auto &[name, theme, systemDark] : {NamedTheme{"dark", Theme::Dark, true},
			NamedTheme{"light", Theme::Light, false}, NamedTheme{"system dark", Theme::System, true},
			NamedTheme{"system light", Theme::System, false}, NamedTheme{"high contrast", Theme::HighContrast, true},
			NamedTheme{"ocean", Theme::Ocean, true}, NamedTheme{"nord", Theme::Nord, true},
			NamedTheme{"dracula", Theme::Dracula, true}, NamedTheme{"cyberpunk", Theme::Cyberpunk, true}})
	{
		SCOPED_TRACE(name);
		const auto colors = tokens.invoke_colors_of(theme, systemDark);
		const std::pair<const char *, slint::Color> surfaces[] = {{"background", colors.background},
			{"sidebar", colors.sidebar}, {"raised", colors.raised}, {"hover", colors.hover},
			{"selection", colors.selection}};
		const std::pair<const char *, slint::Color> inks[] = {{"foreground", colors.foreground},
			{"muted", colors.muted}, {"download", colors.download}, {"upload", colors.upload},
			{"warning", colors.warning}, {"error", colors.error}};
		for (const auto &[surfaceName, surface] : surfaces)
			for (const auto &[inkName, ink] : inks)
				EXPECT_GE(contrast(surface, ink), 4.5) << inkName << " on " << surfaceName;
		EXPECT_GE(contrast(colors.accent, colors.on_accent), 4.5);
		// The outline of a control is not text.
		EXPECT_GE(contrast(colors.background, colors.control_border), 3.0);
		EXPECT_GE(contrast(colors.raised, colors.control_border), 3.0);
	}
}
} // namespace
