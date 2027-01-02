#pragma once

#include "BackgroundTask.hpp"
#include "DetailsModelAdapter.hpp"
#include "DialogCoordinator.hpp"
#include "DialogService.hpp"
#include "LogModelAdapter.hpp"
#include "PreferencesUiController.hpp"
#include "Result.hpp"
#include "SlintControllerFacades.hpp"
#include "SlintModelAdapter.hpp"
#include "SlintRefreshCoordinators.hpp"
#include "TransferController.hpp"
#include "app/App.hpp"
#include "main-window.h"
#include "presentation/LogsPresenter.hpp"
#include "presentation/PreferencesController.hpp"
#include "presentation/SearchPresenter.hpp"
#include "presentation/TorrentDetailsPresenter.hpp"
#include "presentation/TorrentListPresenter.hpp"
#include "presentation/UiStateController.hpp"

#include <slint.h>

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Connects the services to the window: owns the presenters and the controllers,
// routes the callbacks of the stores, and runs the timers.
class SlintAppController
{
public:
	// Tests pass their own dialog service to avoid the native pickers.
	SlintAppController(App &app, slint::ComponentHandle<MainWindow> window,
		std::shared_ptr<DialogService> dialogs = createDialogService());
	~SlintAppController();

	void bind();
	void start();
	Result stop();

	// Items received from the command line. Each one opens the add dialog.
	void queueExternalItems(const std::vector<std::string> &items);
	// Polled on the UI thread for items sent by other instances.
	using ExternalItemSource = std::function<std::optional<std::vector<std::string>>()>;
	void setExternalItemSource(ExternalItemSource source) { externalItemSource_ = std::move(source); }

private:
	void bindShell();
	void bindTorrents();
	void bindDetails();
	void bindSearch();
	void bindLogs();
	void bindPreferences();
	void bindDialogs();

	// Follows the work in progress, then copies what changed to the window.
	void refresh();
	// Shows the effect of a command at once.
	void showTorrents();
	void pollPreferences();
	void pollSystemTheme();
	void reportTorrentEvents(const std::vector<TorrentEvent> &events);
	void autosave();
	void showNextExternalItem();
	void navigate(AppTab tab);
	void runToastAction(const std::string &action);
	void saveLayout();
	void applyUiState(const Presentation::UiStateSnapshot &state);
	static Presentation::UiStateSnapshot uiStateFrom(const PreferencesSettings &preferences);
	Presentation::UiStateSnapshot currentUiState() const;

	App &app_;
	slint::ComponentHandle<MainWindow> window_;
	SlintUi::AliveFlag alive_ = std::make_shared<bool>(true);

	Presentation::TorrentListPresenter torrentPresenter_;
	Presentation::TorrentDetailsPresenter detailsPresenter_;
	Presentation::SearchPresenter searchPresenter_;
	Presentation::LogsPresenter logsPresenter_;
	Presentation::PreferencesController preferencesController_;
	Presentation::UiStateController uiStateController_;
	SlintModelAdapter torrentModel_;
	DetailsModelAdapter detailsModel_;
	LogModelAdapter logModel_;

	SlintUi::NotificationController notifications_;
	SlintUi::Notify notify_;
	SlintUi::NativePicker picker_;
	SlintUi::TorrentUiController torrents_;
	SlintUi::DetailsUiController details_;
	SlintUi::SearchUiController search_;
	SlintUi::LogUiController logs_;
	SlintUi::PreferencesUiController preferences_;
	SlintUi::DialogCoordinator dialogs_;
	SlintUi::TransferController transfer_;
	SlintUi::TorrentRefreshCoordinator torrentRefresh_;
	SlintUi::SearchRefreshCoordinator searchRefresh_;
	SlintUi::LogRefreshCoordinator logRefresh_;
	SlintUi::DetailsRefreshCoordinator detailsRefresh_;

	slint::Timer refreshTimer_;
	slint::Timer autosaveTimer_;
	slint::Timer externalItemTimer_;
	ExternalItemSource externalItemSource_;
	std::deque<std::string> externalItems_;
	bool started_ = false;
	int searchFocusRequest_ = 0;
	std::chrono::steady_clock::time_point lastSystemThemePoll_{};
};
