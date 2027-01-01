#include "SlintAppController.hpp"

#include "AppPaths.hpp"
#include "CredentialStore.hpp"
#include "Logger.hpp"
#include "SlintString.hpp"
#include "SystemUtils.hpp"
#include "utils/TorrentIdentity.hpp"

#include <algorithm>
#include <utility>

using Presentation::NotificationSeverity;
using SlintUi::toStdString;

namespace
{
constexpr std::string_view openFolderAction = "open-folder:";

template <typename Enum>
Enum enumAt(int value, Enum last)
{
	return static_cast<Enum>(std::clamp(value, 0, static_cast<int>(last)));
}
} // namespace

SlintAppController::SlintAppController(App &app, slint::ComponentHandle<MainWindow> window,
	std::shared_ptr<DialogService> dialogs)
	: app_(app), window_(std::move(window)),
	  torrentPresenter_(app.torrentManager()),
	  detailsPresenter_(app.torrentManager(), app.systemOpener()),
	  searchPresenter_(app.searchEngine()),
	  logsPresenter_(app.torrentManager()),
	  preferencesController_(app.torrentManager(), app.searchEngine(), app.settingsConfigManager(),
		[this](int theme) { window_->global<Tokens>().set_theme(enumAt(theme, Theme::HighContrast)); }),
	  uiStateController_(preferencesController_, uiStateFrom(preferencesController_.current()),
		[this](const Presentation::UiStateSnapshot &state) { applyUiState(state); },
		[this](const Result &result) {
			notify_({NotificationSeverity::Warning, "The layout was not saved", result.message});
		}),
	  notifications_(app.systemOpener(), *window_, [this](const std::string &action) { runToastAction(action); }),
	  notify_([this](Presentation::UiNotification notification) { notifications_.notify(std::move(notification)); }),
	  picker_(std::move(dialogs), alive_),
	  torrents_(torrentPresenter_, detailsPresenter_, *window_, [this] { showTorrents(); }, [this] { saveLayout(); }, notify_),
	  details_(detailsPresenter_, *window_, [this] { showTorrents(); }, [this] { saveLayout(); }, notify_),
	  search_(searchPresenter_, *window_, [this] { searchRefresh_.forceRefresh(); }, notify_),
	  logs_(logsPresenter_, logModel_, *window_, notify_),
	  preferences_(preferencesController_, picker_, *window_),
	  dialogs_(app.torrentManager(), picker_, *window_, alive_,
		[this] { return preferencesController_.current().downloadPath; }, [this] { showTorrents(); }, notify_),
	  transfer_(app, *window_, alive_, [this] { return preferencesController_.current().downloadPath; }, notify_),
	  torrentRefresh_(app.torrentManager(), torrentPresenter_, torrentModel_, *window_),
	  searchRefresh_(searchPresenter_, app.searchEngine(), app.torrentManager(), *window_),
	  logRefresh_(logsPresenter_, logModel_, *window_),
	  detailsRefresh_(torrentPresenter_, detailsPresenter_, detailsModel_, *window_)
{
	preferencesController_.setAutomationCallback(
		[this](const PreferencesSettings &settings) { return app_.applyAutomation(settings); });
}

SlintAppController::~SlintAppController()
{
	*alive_ = false;
}

void SlintAppController::bind()
{
	window_->window().on_close_requested([] {
		slint::quit_event_loop();
		return slint::CloseRequestResponse::HideWindow;
	});
	bindShell();
	bindTorrents();
	bindDetails();
	bindSearch();
	bindLogs();
	bindPreferences();
	bindDialogs();
}

void SlintAppController::bindShell()
{
	const auto &shell = window_->global<AppState>();
	shell.on_navigate([this](AppTab tab) { navigate(tab); });
	shell.on_layout_changed([this] {
		saveLayout();
		detailsRefresh_.invalidate();
	});
	shell.on_quit([] { slint::quit_event_loop(); });

	const auto &transfer = window_->global<TransferStore>();
	transfer.on_override_limits([this](int profile, int minutes) { transfer_.overrideLimits(profile, minutes); });
	transfer.on_clear_override([this] { transfer_.clearOverride(); });

	const auto &toast = window_->global<ToastStore>();
	toast.on_dismiss([this] { notifications_.dismiss(); });
	toast.on_trigger([this] { notifications_.activateAction(); });
}

void SlintAppController::bindTorrents()
{
	const auto &store = window_->global<TorrentStore>();
	store.on_select([this](const auto &id, bool toggle, bool range) { torrents_.select(toStdString(id), toggle, range); });
	store.on_select_all([this] { torrents_.selectAll(); });
	store.on_clear_selection([this] { torrents_.clearSelection(); });
	store.on_move_selection([this](int offset, bool extend) { torrents_.moveSelection(offset, extend); });
	store.on_sort_by([this](TorrentSort field) { torrents_.sortBy(field); });
	store.on_set_category([this](TorrentCategory category) { torrents_.setCategory(category); });
	store.on_set_filter([this](const auto &filter) { torrents_.setTextFilter(toStdString(filter)); });
	store.on_run([this](UiTorrentCommand command) { torrents_.run(command); });
	store.on_remove([this] { torrents_.askRemove(); });
	store.on_move_data([this] { torrents_.askMove(); });
	store.on_copy_magnet([this] { torrents_.copyMagnet(); });
	store.on_open_folder([this] { torrents_.openFolder(); });
	store.on_preview([this] { details_.preview(); });
	store.on_toggle_paused([this](const auto &id) { torrents_.togglePaused(toStdString(id)); });
	store.on_pause_all([this] { torrents_.pauseAll(); });
	store.on_resume_all([this] { torrents_.resumeAll(); });
}

void SlintAppController::bindDetails()
{
	const auto &store = window_->global<DetailsStore>();
	store.on_select_tab([this](DetailsTab tab) { details_.selectTab(tab); });
	store.on_preview_file([this](int index) { details_.previewFile(index); });
	store.on_set_file_priority([this](int index, int priority) { details_.setFilePriority(index, priority); });
	store.on_set_all_priorities([this](int priority) { details_.setAllPriorities(priority); });
	store.on_copy_text([this](const auto &text) { details_.copyText(toStdString(text)); });
	store.on_add_tracker([this] { details_.askTracker(); });
	store.on_remove_tracker([this](const auto &url) { details_.removeTracker(toStdString(url)); });
	store.on_apply_limits([this](const auto &download, const auto &upload) {
		details_.applyLimits(toStdString(download), toStdString(upload));
	});
	store.on_set_sequential([this](bool enabled) { details_.setSequential(enabled); });
}

void SlintAppController::bindSearch()
{
	const auto &store = window_->global<SearchStore>();
	store.on_execute([this](const auto &query) { search_.execute(toStdString(query)); });
	store.on_cancel([this] { search_.cancel(); });
	store.on_load_more([this] { search_.loadMore(); });
	store.on_sort_by([this](SearchSort field) { search_.sortBy(field); });
	store.on_add([this](const auto &id) {
		if (const auto *result = search_.find(toStdString(id)); result && !result->magnetUri.empty())
			dialogs_.openAdd(result->magnetUri, result->name);
	});
	store.on_copy_magnet([this](const auto &id) { search_.copyMagnet(toStdString(id)); });
	store.on_toggle_favorite([this](const auto &id) { search_.toggleFavorite(toStdString(id)); });
	store.on_remove_favorite([this](const auto &id) { search_.removeFavorite(toStdString(id)); });
	store.on_clear_history([this] { search_.clearHistory(); });
}

void SlintAppController::bindLogs()
{
	const auto &store = window_->global<LogStore>();
	store.on_set_level([this](LogLevel level, bool enabled) { logs_.setLevel(level, enabled); });
	store.on_set_filter([this](const auto &filter) { logs_.setTextFilter(toStdString(filter)); });
	store.on_clear([this] { logs_.clear(); });
	store.on_export([this] { logs_.exportReport(); });
	store.on_copy([this](const auto &text) { logs_.copy(toStdString(text)); });
}

void SlintAppController::bindPreferences()
{
	const auto &store = window_->global<PreferencesStore>();
	store.on_change_theme([this](Theme theme) {
		window_->global<Tokens>().set_theme(theme);
		lastSystemThemePoll_ = {};
		pollSystemTheme();
		saveLayout();
	});
	store.on_save([this] { preferences_.save(); });
	store.on_discard([this] { preferences_.discard(); });
	store.on_browse_download_path([this] { preferences_.browseDownloadPath(); });
	store.on_add_profile([this] { preferences_.addProfile(); });
	store.on_update_profile([this](int index, const ProfileRow &row) { preferences_.updateProfile(index, row); });
	store.on_remove_profile([this](int index) { preferences_.removeProfile(index); });
	store.on_add_rule([this] { preferences_.addRule(); });
	store.on_update_rule([this](int index, const RuleRow &row) { preferences_.updateRule(index, row); });
	store.on_remove_rule([this](int index) { preferences_.removeRule(index); });
	store.on_add_folder([this] { preferences_.addFolder(); });
	store.on_update_folder([this](int index, const WatchedFolderRow &row) { preferences_.updateFolder(index, row); });
	store.on_remove_folder([this](int index) { preferences_.removeFolder(index); });
	store.on_browse_folder([this](int index, int field) { preferences_.browseFolder(index, field); });
	store.on_test_torznab([this] { preferences_.testTorznab(); });
	store.on_test_proxy([this] { preferences_.testProxy(); });
	store.on_cancel_test([this] { preferences_.cancelTest(); });
}

void SlintAppController::bindDialogs()
{
	const auto &store = window_->global<DialogStore>();
	store.on_show([this](DialogKind kind) { dialogs_.show(kind); });
	store.on_close([this] { dialogs_.close(); });
	store.on_source_edited([this](const auto &source) { dialogs_.sourceEdited(toStdString(source)); });
	store.on_browse_source([this] { dialogs_.browseSource(); });
	store.on_browse_directory([this] { dialogs_.browseDirectory(); });
	store.on_confirm_add([this] { dialogs_.confirmAdd(); });
	store.on_confirm_remove([this](RemovalMode mode) { torrents_.confirmRemove(mode); });
	store.on_confirm_move([this] { torrents_.confirmMove(); });
	store.on_confirm_tracker([this] { details_.confirmTracker(); });
}

void SlintAppController::start()
{
	const auto settings = preferencesController_.current();
	window_->global<AppState>().set_version(slint::SharedString(HYPERTUBE_VERSION));
	applyUiState(uiStateFrom(settings));
	torrents_.restoreSort(settings.ui.sortField, settings.ui.sortAscending);
	preferences_.load();
	started_ = true;

	// Reading the keychain can wait for the user.
	Utils::CredentialStore::asyncRefreshStatus({"torznab_api_key", "proxy_password"},
		[this, guard = std::weak_ptr<bool>(alive_)] {
			slint::invoke_from_event_loop([this, guard] {
				if (const auto alive = guard.lock(); alive && *alive && started_)
					preferences_.refreshCredentials();
			});
		});

	searchRefresh_.forceRefresh();
	refresh();
	refreshTimer_.start(slint::TimerMode::Repeated, std::chrono::milliseconds(250), [this] { refresh(); });
	autosaveTimer_.start(slint::TimerMode::Repeated, std::chrono::seconds(30), [this] { autosave(); });
	externalItemTimer_.start(slint::TimerMode::Repeated, std::chrono::milliseconds(500), [this] {
		if (const auto items = externalItemSource_ ? externalItemSource_() : std::nullopt)
		{
			queueExternalItems(*items);
			window_->window().set_minimized(false);
		}
		showNextExternalItem();
	});
	showNextExternalItem();
}

Result SlintAppController::stop()
{
	refreshTimer_.stop();
	autosaveTimer_.stop();
	externalItemTimer_.stop();
	started_ = false;

	Result result = uiStateController_.flush();
	preferencesController_.cancelConnectionTest();
	const Result connectionTest = preferencesController_.waitForConnectionTest();
	if (!connectionTest)
		Utils::Logger::info("search", "Preferences connection test finished during shutdown: " + connectionTest.message);
	const Result preferences = preferencesController_.waitForSave();
	if (!preferences)
		result = preferences;
	if (uiStateController_.hasPending())
	{
		const Result finalUi = uiStateController_.flush();
		if (!finalUi)
			result = finalUi;
	}
	if (!result)
		Utils::Logger::warning("app", "Slint preferences could not be finalized: " + result.message);
	return result;
}

void SlintAppController::queueExternalItems(const std::vector<std::string> &items)
{
	constexpr std::size_t maxQueuedItems = 100;
	for (const auto &item : items)
	{
		if (externalItems_.size() >= maxQueuedItems)
		{
			Utils::Logger::warning("app", "Too many items to open; the remaining ones were ignored");
			return;
		}
		externalItems_.push_back(item);
	}
}

void SlintAppController::showNextExternalItem()
{
	// Never replace a dialog the user is filling in.
	if (externalItems_.empty() || dialogs_.isOpen())
		return;
	const std::string item = std::move(externalItems_.front());
	externalItems_.pop_front();
	dialogs_.openAdd(item);
}

void SlintAppController::refresh()
{
	pollPreferences();
	pollSystemTheme();
	details_.poll();
	transfer_.tick();

	if (auto snapshot = app_.torrentManager().pollPersistenceSnapshot())
	{
		if (snapshot->success)
			app_.torrentsConfigManager().saveTorrents(std::move(snapshot->torrents));
		else
			Utils::Logger::warning("app", "Autosave fast-resume snapshot failed: " + snapshot->errorMessage);
	}

	const auto tab = window_->global<AppState>().get_active_tab();
	reportTorrentEvents(logRefresh_.refresh(tab));
	searchRefresh_.refreshIfNeeded(tab);
	torrentRefresh_.refresh(tab);
	detailsRefresh_.refresh(tab);
	notifications_.drain();
}

void SlintAppController::showTorrents()
{
	const auto tab = window_->global<AppState>().get_active_tab();
	torrentRefresh_.invalidate();
	detailsRefresh_.invalidate();
	torrentRefresh_.refresh(tab);
	detailsRefresh_.refresh(tab);
}

void SlintAppController::pollPreferences()
{
	preferences_.poll();
	if (const auto result = uiStateController_.poll())
		preferences_.saveFinished(*result);
}

void SlintAppController::pollSystemTheme()
{
	const auto &tokens = window_->global<Tokens>();
	const auto now = std::chrono::steady_clock::now();
	if (tokens.get_theme() != Theme::System
		|| (lastSystemThemePoll_ != std::chrono::steady_clock::time_point{}
			&& now - lastSystemThemePoll_ < std::chrono::seconds(5)))
		return;
	lastSystemThemePoll_ = now;
	tokens.set_system_dark(Utils::SystemUtils::systemPrefersDarkTheme());
}

void SlintAppController::reportTorrentEvents(const std::vector<TorrentEvent> &events)
{
	for (const auto &event : events)
	{
		Presentation::UiNotification notification;
		notification.message = event.message;
		switch (event.type)
		{
		case TorrentEventType::Finished:
			notification.severity = NotificationSeverity::Success;
			notification.title = "Download finished";
			if (event.hash)
			{
				notification.actionLabel = "Open folder";
				notification.actionId = std::string(openFolderAction) + Utils::TorrentIdentity::id(*event.hash);
			}
			break;
		case TorrentEventType::StorageMoved:
			notification.severity = NotificationSeverity::Success;
			notification.title = "Data moved";
			break;
		case TorrentEventType::StorageMoveFailed:
			notification.severity = NotificationSeverity::Error;
			notification.title = "The data was not moved";
			break;
		case TorrentEventType::RatioReached:
			notification.title = "Share ratio reached";
			break;
		default:
			continue;
		}
		notify_(std::move(notification));
	}
}

void SlintAppController::runToastAction(const std::string &action)
{
	if (action.starts_with(openFolderAction))
		torrents_.openFolderOf(action.substr(openFolderAction.size()));
}

void SlintAppController::navigate(AppTab tab)
{
	window_->global<AppState>().set_active_tab(tab);
	if (tab == AppTab::Search)
		window_->global<SearchStore>().set_focus_request(++searchFocusRequest_);
	saveLayout();
	detailsRefresh_.invalidate();
	refresh();
}

void SlintAppController::autosave()
{
	if (!started_)
		return;
	app_.torrentManager().requestPersistenceSnapshot();
	// The save in progress writes the same file. The next autosave catches up.
	if (preferencesController_.isSaving() || uiStateController_.hasPending())
		return;
	app_.searchEngine().saveFavoritesAndHistory(app_.settingsConfigManager());
	app_.settingsConfigManager().save(Utils::AppPaths::settingsConfigPath().string());
}

Presentation::UiStateSnapshot SlintAppController::uiStateFrom(const PreferencesSettings &preferences)
{
	return {preferences.theme, preferences.ui};
}

Presentation::UiStateSnapshot SlintAppController::currentUiState() const
{
	auto state = uiStateFrom(preferencesController_.current());
	const auto &shell = window_->global<AppState>();
	const auto &torrents = window_->global<TorrentStore>();
	state.theme = static_cast<int>(window_->global<Tokens>().get_theme());
	state.layout.sidebarWidth = shell.get_sidebar_width();
	state.layout.bottomPanelHeight = shell.get_details_height();
	state.layout.sidebarCollapsed = shell.get_sidebar_collapsed();
	state.layout.detailsCollapsed = shell.get_details_collapsed();
	state.layout.selectedMainTab = static_cast<int>(shell.get_active_tab());
	state.layout.selectedDetailsTab = static_cast<int>(window_->global<DetailsStore>().get_tab());
	state.layout.sortField = static_cast<int>(torrents.get_sort());
	state.layout.sortAscending = torrents.get_sort_ascending();
	return state;
}

void SlintAppController::saveLayout()
{
	uiStateController_.request(currentUiState());
}

void SlintAppController::applyUiState(const Presentation::UiStateSnapshot &state)
{
	window_->global<Tokens>().set_theme(enumAt(state.theme, Theme::HighContrast));
	const auto &shell = window_->global<AppState>();
	shell.set_sidebar_width(std::clamp(state.layout.sidebarWidth, 120, 600));
	shell.set_details_height(std::clamp(state.layout.bottomPanelHeight, 120, 600));
	shell.set_sidebar_collapsed(state.layout.sidebarCollapsed);
	shell.set_details_collapsed(state.layout.detailsCollapsed);
	shell.set_active_tab(enumAt(state.layout.selectedMainTab, AppTab::Favorites));
	window_->global<DetailsStore>().set_tab(enumAt(state.layout.selectedDetailsTab, DetailsTab::Settings));
}
