#include "SlintRefreshCoordinators.hpp"

#include "Logger.hpp"
#include "ModelSync.hpp"
#include "SlintString.hpp"

#include <algorithm>

namespace SlintUi
{
TorrentRefreshCoordinator::TorrentRefreshCoordinator(TorrentManager &manager,
	Presentation::TorrentListPresenter &presenter, SlintModelAdapter &model,
	std::shared_ptr<slint::VectorModel<CategoryRow>> categories, MainWindow &window,
	bool &viewDirty, std::vector<Presentation::TorrentRowDto> &visibleRows)
	: manager_(manager), presenter_(presenter), model_(model), categories_(std::move(categories)),
	  window_(window), viewDirty_(viewDirty), visibleRows_(visibleRows)
{
}

void TorrentRefreshCoordinator::refresh(AppTab activeTab)
{
	manager_.requestStatusRefresh();
	const auto revision = manager_.getStatusRevision();
	if (revision != lastStatusRevision_ || viewDirty_)
	{
		std::vector<CategoryRow> categories;
		for (const auto &category : presenter_.buildCategories())
			categories.push_back(CategoryRow{static_cast<TorrentCategory>(category.id),
				SlintUi::toSharedString(category.label), category.count});
		syncModel(*categories_, categories);
		window_.set_categories(categories_);
		if (activeTab == AppTab::Torrents)
		{
			visibleRows_ = presenter_.buildRows();
			model_.update(visibleRows_);
			window_.set_torrent_rows(model_.model());
		}
		viewDirty_ = false;
		lastStatusRevision_ = revision;
	}
	const auto torrents = manager_.getTorrentSnapshot();
	const auto statuses = manager_.getStatusCache();
	const bool waiting = !torrents.empty() && (!statuses || statuses->empty());
	window_.set_startup_state(slint::SharedString(waiting ? "Loading torrent statuses..." : "Ready"));
}

SearchRefreshCoordinator::SearchRefreshCoordinator(Presentation::SearchPresenter &presenter,
	SearchEngine &engine, SearchModelAdapter &results, SearchModelAdapter &favorites,
	std::shared_ptr<slint::VectorModel<slint::SharedString>> recent, MainWindow &window)
	: presenter_(presenter), engine_(engine), results_(results), favorites_(favorites),
	  recent_(std::move(recent)), window_(window)
{
}

void SearchRefreshCoordinator::refreshIfNeeded(AppTab activeTab)
{
	const bool visible = activeTab == AppTab::Search || activeTab == AppTab::Favorites;
	if (!visible && !presenter_.isSearching())
		return;
	presenter_.update();
	if (presenter_.revision() != lastRevision_ || presenter_.isSearching())
		forceRefresh();
}

void SearchRefreshCoordinator::forceRefresh()
{
	results_.update(presenter_.buildResultRows());
	window_.set_search_rows(results_.model());
	favorites_.update(presenter_.buildResultRows(true));
	window_.set_favorite_rows(favorites_.model());
	std::vector<slint::SharedString> recent;
	const auto history = engine_.getSearchHistory();
	for (std::size_t index = 0; index < history.size() && index < 5; ++index)
		recent.push_back(SlintUi::toSharedString(history[index]));
	syncModel(*recent_, recent);
	window_.set_recent_searches(recent_);
	window_.set_search_loading(presenter_.isSearching());
	window_.set_search_can_load_more(presenter_.hasMore() && !presenter_.query().empty());
	std::string message = presenter_.stateMessage();
	if (message.empty() && presenter_.isSearching())
		message = "Searching...";
	window_.set_search_state_message(SlintUi::toSharedString(message));
	window_.set_favorites_state_message(SlintUi::toSharedString(presenter_.favorites().empty()
		? "Save search results here for quick access." : "Saved search results"));
	lastRevision_ = presenter_.revision();
}

LogRefreshCoordinator::LogRefreshCoordinator(Presentation::LogsPresenter &presenter,
	LogModelAdapter &model, MainWindow &window)
	: presenter_(presenter), model_(model), window_(window)
{
}

void LogRefreshCoordinator::refresh(AppTab activeTab)
{
	presenter_.update();
	const auto revision = Utils::Logger::revision();
	if (activeTab != AppTab::Logs || revision == lastRevision_)
		return;
	model_.update(presenter_.buildRows());
	window_.set_log_rows(model_.model());
	lastRevision_ = revision;
}

DetailsRefreshCoordinator::DetailsRefreshCoordinator(Presentation::TorrentListPresenter &torrentPresenter,
	Presentation::TorrentDetailsPresenter &detailsPresenter, DetailsModelAdapter &model,
	MainWindow &window, int &selectedTab, std::vector<Presentation::TorrentRowDto> &visibleRows)
	: torrentPresenter_(torrentPresenter), detailsPresenter_(detailsPresenter), model_(model),
	  window_(window), selectedTab_(selectedTab), visibleRows_(visibleRows)
{
}

void DetailsRefreshCoordinator::reset()
{
	lastRefresh_ = {};
	lastRevision_ = 0;
	lastTorrentId_.clear();
	shownLimits_.reset();
	lastTab_ = -1;
}

void DetailsRefreshCoordinator::clearSelection(const std::string &message)
{
	detailsPresenter_.setSelectedTorrent(std::nullopt);
	clear(message);
}

void DetailsRefreshCoordinator::clearDetailsContentPreservingSelection(
	const std::string &id, const std::string &name, const std::string &message)
{
	lastTorrentId_.clear();
	shownLimits_.reset();
	window_.set_selected_torrent_id(SlintUi::toSharedTorrentId(id));
	window_.set_selected_torrent_name(SlintUi::toSharedString(name));
	window_.set_selected_torrent_state(slint::SharedString());
	window_.set_selected_torrent_progress(slint::SharedString());
	window_.set_selected_torrent_progress_value(0.0f);
	window_.set_selected_torrent_size(slint::SharedString());
	window_.set_selected_torrent_down_rate(slint::SharedString());
	window_.set_selected_torrent_up_rate(slint::SharedString());
	window_.set_selected_torrent_eta(slint::SharedString());
	window_.set_selected_torrent_save_path(slint::SharedString());
	window_.set_selected_download_limit(slint::SharedString());
	window_.set_selected_upload_limit(slint::SharedString());
	window_.set_selected_torrent_paused(false);
	window_.set_selected_sequential_download(false);
	window_.set_details_message(SlintUi::toSharedString(message));
	model_.updateFiles({});
	model_.updatePeers({});
	model_.updateTrackers({});
}

void DetailsRefreshCoordinator::clear(const std::string &message)
{
	window_.set_selected_torrent_id(slint::SharedString());
	window_.set_selected_torrent_name(slint::SharedString());
	window_.set_selected_torrent_state(slint::SharedString());
	window_.set_selected_torrent_progress(slint::SharedString());
	window_.set_selected_torrent_progress_value(0.0f);
	window_.set_selected_torrent_size(slint::SharedString());
	window_.set_selected_torrent_down_rate(slint::SharedString());
	window_.set_selected_torrent_up_rate(slint::SharedString());
	window_.set_selected_torrent_eta(slint::SharedString());
	window_.set_selected_torrent_save_path(slint::SharedString());
	window_.set_selected_download_limit(slint::SharedString());
	window_.set_selected_upload_limit(slint::SharedString());
	window_.set_selected_torrent_paused(false);
	window_.set_selected_sequential_download(false);
	window_.set_details_message(SlintUi::toSharedString(message));
	model_.updateFiles({});
	model_.updatePeers({});
	model_.updateTrackers({});
	reset();
}

void DetailsRefreshCoordinator::refresh(AppTab activeTab)
{
	if (activeTab != AppTab::Torrents)
		return;
	const auto now = std::chrono::steady_clock::now();
	const auto interval = selectedTab_ == 2 || selectedTab_ == 3
		? std::chrono::seconds(2) : std::chrono::milliseconds(500);
	if (lastRefresh_ != std::chrono::steady_clock::time_point{} && now - lastRefresh_ < interval)
		return;
	lastRefresh_ = now;
	const std::string selectedId = torrentPresenter_.selectedId();
	if (selectedId.empty())
	{
		clearSelection();
		return;
	}

	const Presentation::TorrentRowDto *selectedRow = nullptr;
	for (const auto &row : visibleRows_)
		if (row.id == selectedId) { selectedRow = &row; break; }
	std::optional<Presentation::TorrentRowDto> resolved;
	if (!selectedRow)
	{
		resolved = torrentPresenter_.findRowById(selectedId);
		if (resolved) selectedRow = &*resolved;
	}
	if (!selectedRow)
	{
		const auto availability = torrentPresenter_.availabilityForId(selectedId);
		if (availability.state == Presentation::TorrentAvailability::InvalidId)
			Presentation::logInvalidTorrentId(selectedId, torrentPresenter_.collectionRevision(),
				torrentPresenter_.registrySize());
		clearSelection(Presentation::availabilityMessage(availability));
		return;
	}

	const bool selectionChanged = selectedId != lastTorrentId_;
	if (selectionChanged)
	{
		clearDetailsContentPreservingSelection(selectedRow->id, selectedRow->name, "Loading details...");
	}

	const auto hash = torrentPresenter_.hashForId(selectedRow->id);
	const auto availability = torrentPresenter_.availabilityForId(selectedId);
	detailsPresenter_.setSelectedTorrent(hash);
	detailsPresenter_.setSelectedTab(static_cast<Presentation::DetailsTab>(selectedTab_));
	const auto details = detailsPresenter_.buildGeneral();
	window_.set_selected_torrent_id(SlintUi::toSharedTorrentId(selectedRow->id));
	window_.set_selected_torrent_name(SlintUi::toSharedString(selectedRow->name));
	window_.set_selected_torrent_paused(selectedRow->paused);
	if (!details)
	{
		const auto availability = torrentPresenter_.availabilityForId(selectedId);
		clearDetailsContentPreservingSelection(selectedRow->id, selectedRow->name, Presentation::availabilityMessage(availability));
		return;
	}
	window_.set_selected_torrent_state(SlintUi::toSharedString(details->stateLabel));
	window_.set_selected_torrent_progress(SlintUi::toSharedString(details->progressLabel));
	window_.set_selected_torrent_progress_value(details->progress);
	window_.set_selected_torrent_size(SlintUi::toSharedString(details->sizeLabel));
	window_.set_selected_torrent_down_rate(SlintUi::toSharedString(details->downloadRateLabel));
	window_.set_selected_torrent_up_rate(SlintUi::toSharedString(details->uploadRateLabel));
	window_.set_selected_torrent_eta(SlintUi::toSharedString(details->etaLabel));
	window_.set_selected_torrent_save_path(SlintUi::toSharedString(details->savePath));
	if (const auto settings = detailsPresenter_.buildSettings())
	{
		window_.set_selected_sequential_download(settings->sequentialDownload);
		// These fields are editable: write them only when the limits change, or
		// the periodic refresh erases what the user is typing.
		const std::pair limits{settings->downloadLimitBytes, settings->uploadLimitBytes};
		if (shownLimits_ != limits)
		{
			window_.set_selected_download_limit(SlintUi::toSharedString(std::to_string(limits.first)));
			window_.set_selected_upload_limit(SlintUi::toSharedString(std::to_string(limits.second)));
			shownLimits_ = limits;
		}
	}
	else
	{
		window_.set_selected_sequential_download(false);
		window_.set_selected_download_limit(slint::SharedString());
		window_.set_selected_upload_limit(slint::SharedString());
		shownLimits_.reset();
	}
	// Publish the message once: an intermediate value redraws the window on
	// every refresh, even when the final text is unchanged.
	std::string message = Presentation::availabilityMessage(availability);
	if (message.empty())
		message = "General";
	if (selectedTab_ >= 1 && selectedTab_ <= 3)
	{
		const auto section = detailsPresenter_.buildSection(detailsPresenter_.selectedTab());
		const bool changed = selectionChanged || lastTab_ != selectedTab_
			|| lastRevision_ != section.revision;
		if (changed && selectedTab_ == 1) model_.updateFiles(section.files);
		if (changed && selectedTab_ == 2) model_.updatePeers(section.peers);
		if (changed && selectedTab_ == 3) model_.updateTrackers(section.trackers);
		lastRevision_ = section.revision;
		if (!section.message.empty()) message = section.message;
		else if (section.state == Presentation::DetailsState::Loading) message = "Loading details...";
		else if (section.files.empty() && section.peers.empty() && section.trackers.empty()) message = "No details available";
	}
	else if (selectedTab_ == 4)
		message = "Settings ready";
	window_.set_details_message(SlintUi::toSharedString(message));
	lastTorrentId_ = selectedRow->id;
	lastTab_ = selectedTab_;
}

NotificationController::NotificationController(Utils::SystemUtils::SystemOpener &opener,
	Presentation::TorrentListPresenter &presenter, MainWindow &window)
	: opener_(opener), presenter_(presenter), window_(window)
{
}

void NotificationController::notify(Presentation::UiNotification notification)
{
	queue_.enqueue(std::move(notification));
}

void NotificationController::dismiss()
{
	queue_.dismiss();
	window_.set_toast_visible(false);
}

void NotificationController::activateAction()
{
	// Actions are represented by stable IDs in the toolkit-neutral model. The
	// first UI iteration has no action handlers yet, so activation dismisses the
	// current notification and keeps the callback safe for future actions.
	dismiss();
}

void NotificationController::drain()
{
	for (const auto &operation : opener_.drainResults())
	{
		Presentation::UiNotification notification;
		notification.severity = operation.result ? Presentation::NotificationSeverity::Success
			: Presentation::NotificationSeverity::Error;
		notification.title = operation.result ? "Operation complete" : "Operation failed";
		notification.message = operation.result ? (operation.kind == Utils::SystemUtils::OpenOperationKind::Explorer
			? "Folder opened successfully" : "Preview opened successfully") : operation.result.message;
		notify(std::move(notification));
	}
	queue_.tick();
	if (const auto &notification = queue_.current())
	{
		const auto severity = [](Presentation::NotificationSeverity value)
		{
			switch (value)
			{
			case Presentation::NotificationSeverity::Success: return "success";
			case Presentation::NotificationSeverity::Warning: return "warning";
			case Presentation::NotificationSeverity::Error: return "error";
			case Presentation::NotificationSeverity::Info: return "info";
			}
			return "info";
		};
		window_.set_toast_title(SlintUi::toSharedString(notification->title));
		window_.set_toast_message(SlintUi::toSharedString(notification->message));
		window_.set_toast_severity(slint::SharedString(severity(notification->severity)));
		window_.set_toast_action_label(SlintUi::toSharedString(notification->actionLabel));
		window_.set_toast_visible(true);
	}
	else
	{
		window_.set_toast_visible(false);
	}
}
} // namespace SlintUi
