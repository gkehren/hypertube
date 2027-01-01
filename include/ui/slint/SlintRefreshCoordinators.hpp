#pragma once

#include "DetailsModelAdapter.hpp"
#include "LogModelAdapter.hpp"
#include "SearchModelAdapter.hpp"
#include "SlintModelAdapter.hpp"
#include "SystemUtils.hpp"
#include "TorrentManager.hpp"
#include "main-window.h"
#include "presentation/LogsPresenter.hpp"
#include "presentation/SearchPresenter.hpp"
#include "presentation/TorrentDetailsPresenter.hpp"
#include "presentation/TorrentListPresenter.hpp"
#include "presentation/UiNotifications.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Each coordinator copies the state of one presenter to the window, and only
// when that state changed.
namespace SlintUi
{
class TorrentRefreshCoordinator
{
public:
	TorrentRefreshCoordinator(TorrentManager &manager, Presentation::TorrentListPresenter &presenter,
		SlintModelAdapter &model, MainWindow &window);
	void refresh(AppTab activeTab);
	// The selection, the order or a filter changed.
	void invalidate() { dirty_ = true; }
	const std::shared_ptr<slint::VectorModel<CategoryRow>> &categories() const { return categories_; }

private:
	TorrentManager &manager_;
	Presentation::TorrentListPresenter &presenter_;
	SlintModelAdapter &model_;
	std::shared_ptr<slint::VectorModel<CategoryRow>> categories_;
	MainWindow &window_;
	std::uint64_t lastStatusRevision_ = 0;
	bool dirty_ = true;
};

class SearchRefreshCoordinator
{
public:
	SearchRefreshCoordinator(Presentation::SearchPresenter &presenter, SearchEngine &engine, TorrentManager &torrents,
		MainWindow &window);
	void refreshIfNeeded(AppTab activeTab);
	void forceRefresh();

private:
	void updateKnownTorrents();

	Presentation::SearchPresenter &presenter_;
	SearchEngine &engine_;
	TorrentManager &torrents_;
	SearchModelAdapter results_;
	SearchModelAdapter favorites_;
	std::shared_ptr<slint::VectorModel<slint::SharedString>> recent_;
	MainWindow &window_;
	std::uint64_t lastRevision_ = 0;
	std::optional<std::uint64_t> lastCollectionRevision_;
};

class LogRefreshCoordinator
{
public:
	LogRefreshCoordinator(Presentation::LogsPresenter &presenter, LogModelAdapter &model, MainWindow &window);
	// Returns the events of the torrents since the last call.
	std::vector<TorrentEvent> refresh(AppTab activeTab);

private:
	Presentation::LogsPresenter &presenter_;
	LogModelAdapter &model_;
	std::uint64_t lastRevision_ = 0;
};

class DetailsRefreshCoordinator
{
public:
	DetailsRefreshCoordinator(Presentation::TorrentListPresenter &torrentPresenter,
		Presentation::TorrentDetailsPresenter &detailsPresenter, DetailsModelAdapter &model, MainWindow &window);
	void refresh(AppTab activeTab);
	// Makes the next refresh run at once.
	void invalidate() { lastRefresh_ = {}; }

private:
	void clear(LoadState state, const std::string &message);
	void showSummary(const Presentation::TorrentRowDto &row, const Presentation::TorrentGeneralDetailsDto &details);
	void showLimits();
	void showSection(DetailsTab tab);

	Presentation::TorrentListPresenter &torrentPresenter_;
	Presentation::TorrentDetailsPresenter &detailsPresenter_;
	DetailsModelAdapter &model_;
	MainWindow &window_;
	std::string shownId_;
	std::optional<std::pair<int, int>> shownLimits_;
	std::chrono::steady_clock::time_point lastRefresh_{};
};

class NotificationController
{
public:
	// onAction receives the identifier of the action the user chose.
	NotificationController(Utils::SystemUtils::SystemOpener &opener, MainWindow &window,
		std::function<void(const std::string &)> onAction);
	void notify(Presentation::UiNotification notification);
	void dismiss();
	void activateAction();
	void drain();

private:
	void show();

	Utils::SystemUtils::SystemOpener &opener_;
	MainWindow &window_;
	std::function<void(const std::string &)> onAction_;
	Presentation::NotificationQueue queue_;
};
} // namespace SlintUi
