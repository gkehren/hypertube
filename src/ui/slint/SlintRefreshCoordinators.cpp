#include "SlintRefreshCoordinators.hpp"

#include "Logger.hpp"
#include "ModelSync.hpp"
#include "SlintString.hpp"
#include "presentation/UiFormatters.hpp"
#include "utils/TorrentIdentity.hpp"

#include <algorithm>
#include <unordered_set>

namespace SlintUi
{
TorrentRefreshCoordinator::TorrentRefreshCoordinator(TorrentManager &manager,
	Presentation::TorrentListPresenter &presenter, SlintModelAdapter &model, MainWindow &window)
	: manager_(manager), presenter_(presenter), model_(model),
	  categories_(std::make_shared<slint::VectorModel<CategoryRow>>()), window_(window)
{
	const auto &store = window_.global<TorrentStore>();
	store.set_categories(categories_);
	store.set_rows(model_.model());
}

void TorrentRefreshCoordinator::refresh(AppTab activeTab)
{
	manager_.requestStatusRefresh();
	const auto revision = manager_.getStatusRevision();
	if (revision == lastStatusRevision_ && !dirty_)
		return;
	lastStatusRevision_ = revision;

	std::vector<CategoryRow> categories;
	for (const auto &category : presenter_.buildCategories())
	{
		CategoryRow row{};
		row.filter = static_cast<TorrentCategory>(category.id);
		row.label = toSharedString(category.label);
		row.count = category.count;
		categories.push_back(std::move(row));
	}
	syncModel(*categories_, categories);
	// Rows are rebuilt when the list is shown again.
	dirty_ = activeTab != AppTab::Torrents;
	if (!dirty_)
		model_.update(presenter_.buildRows());

	const auto &store = window_.global<TorrentStore>();
	const auto total = presenter_.totalCount();
	const auto statuses = manager_.getStatusCache();
	store.set_total(static_cast<int>(total));
	store.set_loading(total > 0 && (!statuses || statuses->empty()));
	store.set_selected_count(static_cast<int>(presenter_.selectedCount()));
	store.set_selected_id(toSharedString(presenter_.selectedId()));
	store.set_selected_paused(presenter_.selectionPaused());
}

SearchRefreshCoordinator::SearchRefreshCoordinator(Presentation::SearchPresenter &presenter,
	SearchEngine &engine, TorrentManager &torrents, MainWindow &window)
	: presenter_(presenter), engine_(engine), torrents_(torrents),
	  recent_(std::make_shared<slint::VectorModel<slint::SharedString>>()), window_(window)
{
	const auto &store = window_.global<SearchStore>();
	store.set_results(results_.model());
	store.set_favorites(favorites_.model());
	store.set_recent(recent_);
}

void SearchRefreshCoordinator::updateKnownTorrents()
{
	const auto revision = torrents_.getTorrentCollectionRevision();
	if (lastCollectionRevision_ == revision)
		return;
	lastCollectionRevision_ = revision;
	std::unordered_set<std::string> hashes;
	for (const auto &torrent : torrents_.getTorrentSnapshot())
	{
		if (torrent.hash.has_v1())
			hashes.insert(Utils::TorrentIdentity::digestHex(torrent.hash.v1));
		if (torrent.hash.has_v2())
			hashes.insert(Utils::TorrentIdentity::digestHex(torrent.hash.v2));
	}
	presenter_.setKnownHashes(std::move(hashes));
}

void SearchRefreshCoordinator::refreshIfNeeded(AppTab activeTab)
{
	const bool visible = activeTab == AppTab::Search || activeTab == AppTab::Favorites;
	if (!visible && !presenter_.isSearching())
		return;
	updateKnownTorrents();
	presenter_.update();
	if (presenter_.revision() != lastRevision_)
		forceRefresh();
}

void SearchRefreshCoordinator::forceRefresh()
{
	constexpr std::size_t shownSearches = 8;
	results_.update(presenter_.buildResultRows());
	favorites_.update(presenter_.buildResultRows(true));
	std::vector<slint::SharedString> recent;
	for (const auto &query : engine_.getSearchHistory())
	{
		if (recent.size() == shownSearches)
			break;
		recent.push_back(toSharedString(query));
	}
	syncModel(*recent_, recent);

	using Presentation::SearchState;
	const auto state = presenter_.state();
	const auto &store = window_.global<SearchStore>();
	store.set_searching(presenter_.isSearching());
	store.set_can_load_more(presenter_.hasMore() && !presenter_.query().empty() && !presenter_.nextToken().empty());
	store.set_idle(state == SearchState::Idle || state == SearchState::Cancelled);
	store.set_failed(state == SearchState::Failed);
	store.set_message(toSharedString(presenter_.stateMessage()));
	store.set_sort(static_cast<SearchSort>(static_cast<int>(presenter_.sortField())));
	store.set_sort_ascending(presenter_.sortAscending());
	store.set_provider(slint::SharedString(engine_.getActiveSearchProvider() == "torznab" ? "Torznab" : "Torrents-CSV"));
	lastRevision_ = presenter_.revision();
}

LogRefreshCoordinator::LogRefreshCoordinator(Presentation::LogsPresenter &presenter,
	LogModelAdapter &model, MainWindow &window)
	: presenter_(presenter), model_(model)
{
	window.global<LogStore>().set_rows(model_.model());
}

std::vector<TorrentEvent> LogRefreshCoordinator::refresh(AppTab activeTab)
{
	auto events = presenter_.update();
	const auto revision = Utils::Logger::revision();
	if (activeTab == AppTab::Logs && revision != lastRevision_)
	{
		model_.update(presenter_.buildRows());
		lastRevision_ = revision;
	}
	return events;
}

DetailsRefreshCoordinator::DetailsRefreshCoordinator(Presentation::TorrentListPresenter &torrentPresenter,
	Presentation::TorrentDetailsPresenter &detailsPresenter, DetailsModelAdapter &model, MainWindow &window)
	: torrentPresenter_(torrentPresenter), detailsPresenter_(detailsPresenter), model_(model), window_(window)
{
	const auto &store = window_.global<DetailsStore>();
	store.set_files(model_.filesModel());
	store.set_peers(model_.peersModel());
	store.set_trackers(model_.trackersModel());
	store.set_transfer_facts(model_.transferFactsModel());
	store.set_torrent_facts(model_.torrentFactsModel());
}

void DetailsRefreshCoordinator::clear(LoadState state, const std::string &message)
{
	const auto &store = window_.global<DetailsStore>();
	model_.clear();
	store.set_piece_map(model_.pieceMap());
	store.set_summary({});
	store.set_state(state);
	store.set_message(toSharedString(message));
	store.set_download_limit_error({});
	store.set_upload_limit_error({});
	shownId_.clear();
	shownLimits_.reset();
}

void DetailsRefreshCoordinator::refresh(AppTab activeTab)
{
	if (activeTab != AppTab::Torrents)
		return;
	const auto &store = window_.global<DetailsStore>();
	const auto tab = store.get_tab();
	const auto now = std::chrono::steady_clock::now();
	const auto interval = tab == DetailsTab::Peers || tab == DetailsTab::Trackers
		? std::chrono::milliseconds(2000) : std::chrono::milliseconds(500);
	if (lastRefresh_ != std::chrono::steady_clock::time_point{} && now - lastRefresh_ < interval)
		return;
	lastRefresh_ = now;

	const std::string id = torrentPresenter_.selectedId();
	if (id.empty())
	{
		detailsPresenter_.setSelectedTorrent(std::nullopt);
		clear(LoadState::Empty, "Select a torrent to see its details");
		return;
	}
	const auto row = torrentPresenter_.findRowById(id);
	detailsPresenter_.setSelectedTorrent(torrentPresenter_.hashForId(id));
	const auto details = detailsPresenter_.buildGeneral();
	if (!row || !details)
	{
		const auto availability = torrentPresenter_.availabilityForId(id);
		const std::string message = Presentation::availabilityMessage(availability);
		if (availability.state == Presentation::TorrentAvailability::InvalidId)
			Presentation::logInvalidTorrentId(id, torrentPresenter_.collectionRevision(), torrentPresenter_.registrySize());
		const bool failed = availability.state == Presentation::TorrentAvailability::InvalidId
			|| availability.state == Presentation::TorrentAvailability::Error;
		clear(failed ? LoadState::Failed : LoadState::Loading, message.empty() ? "Loading the details" : message);
		return;
	}
	if (id != shownId_)
		clear(LoadState::Loading, "Loading the details");
	shownId_ = id;

	showSummary(*row, *details);
	showLimits();
	if (!window_.global<AppState>().get_details_collapsed())
		showSection(tab);
}

void DetailsRefreshCoordinator::showSummary(const Presentation::TorrentRowDto &row,
	const Presentation::TorrentGeneralDetailsDto &details)
{
	const auto &store = window_.global<DetailsStore>();
	TorrentSummary summary = store.get_summary();
	summary.id = toSharedTorrentId(row.id);
	summary.name = toSharedString(row.name);
	summary.state = SlintModelAdapter::toState(row);
	summary.state_label = toSharedString(row.statusText);
	summary.problem = row.error ? toSharedString(row.statusText) : slint::SharedString();
	summary.progress = details.progress;
	summary.progress_label = toSharedString(details.progressLabel);
	summary.save_path = toSharedString(details.savePath);
	store.set_summary(summary);
}

void DetailsRefreshCoordinator::showLimits()
{
	const auto settings = detailsPresenter_.buildSettings();
	if (!settings)
		return;
	const auto &store = window_.global<DetailsStore>();
	auto summary = store.get_summary();
	summary.sequential = settings->sequentialDownload;
	store.set_summary(summary);
	// These fields are editable: write them only when the limits change, or the
	// periodic refresh erases what the user is typing.
	const std::pair limits{settings->downloadLimitBytes, settings->uploadLimitBytes};
	if (shownLimits_ == limits)
		return;
	store.set_download_limit(toSharedString(Presentation::UiFormatters::formatSpeedLimit(limits.first)));
	store.set_upload_limit(toSharedString(Presentation::UiFormatters::formatSpeedLimit(limits.second)));
	shownLimits_ = limits;
}

void DetailsRefreshCoordinator::showSection(DetailsTab tab)
{
	const auto &store = window_.global<DetailsStore>();
	// Publish the state once: an intermediate value redraws the window on every
	// refresh, even when the final one is unchanged.
	LoadState state = LoadState::Ready;
	std::string message;
	if (tab == DetailsTab::General)
	{
		if (const auto overview = detailsPresenter_.buildOverview())
		{
			model_.updateOverview(*overview);
			store.set_piece_map(model_.pieceMap());
			auto summary = store.get_summary();
			summary.pieces_label = toSharedString(overview->piecesLabel);
			store.set_summary(summary);
		}
	}
	else if (tab != DetailsTab::Settings)
	{
		const auto section = detailsPresenter_.buildSection(static_cast<Presentation::DetailsTab>(static_cast<int>(tab)));
		if (tab == DetailsTab::Files)
			model_.updateFiles(section.files);
		else if (tab == DetailsTab::Peers)
			model_.updatePeers(section.peers);
		else
			model_.updateTrackers(section.trackers);
		const bool empty = section.files.empty() && section.peers.empty() && section.trackers.empty();
		message = section.message;
		switch (section.state)
		{
		case Presentation::DetailsState::Loading:
			state = LoadState::Loading;
			message = "Loading the details";
			break;
		case Presentation::DetailsState::Failed:
			state = LoadState::Failed;
			break;
		case Presentation::DetailsState::Unavailable:
			state = LoadState::Empty;
			break;
		case Presentation::DetailsState::Ready:
			// The trackers stay visible without any, to add the first one.
			if (empty && tab != DetailsTab::Trackers)
			{
				state = LoadState::Empty;
				message = tab == DetailsTab::Peers ? "No peer is connected" : "The list of files is not known yet";
			}
			break;
		}
	}
	store.set_state(state);
	store.set_message(toSharedString(message));
}

NotificationController::NotificationController(Utils::SystemUtils::SystemOpener &opener, MainWindow &window,
	std::function<void(const std::string &)> onAction)
	: opener_(opener), window_(window), onAction_(std::move(onAction))
{
}

void NotificationController::notify(Presentation::UiNotification notification)
{
	queue_.enqueue(std::move(notification));
	show();
}

void NotificationController::dismiss()
{
	queue_.dismiss();
	show();
}

void NotificationController::activateAction()
{
	const auto &current = queue_.current();
	const std::string action = current ? current->actionId : std::string();
	dismiss();
	if (!action.empty() && onAction_)
		onAction_(action);
}

void NotificationController::drain()
{
	// A folder or a file that opens is its own feedback.
	for (const auto &operation : opener_.drainResults())
		if (!operation.result)
			queue_.enqueue({Presentation::NotificationSeverity::Error,
				operation.kind == Utils::SystemUtils::OpenOperationKind::Explorer ? "The folder could not be opened"
					: "The file could not be opened", operation.result.message});
	show();
}

void NotificationController::show()
{
	queue_.tick();
	const auto &store = window_.global<ToastStore>();
	const auto &notification = queue_.current();
	if (notification)
	{
		store.set_title(toSharedString(notification->title));
		store.set_message(toSharedString(notification->message));
		store.set_action(toSharedString(notification->actionLabel));
		store.set_level(static_cast<NoticeLevel>(static_cast<int>(notification->severity)));
	}
	store.set_visible(notification.has_value());
}
} // namespace SlintUi
