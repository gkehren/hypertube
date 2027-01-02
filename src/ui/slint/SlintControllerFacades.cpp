#include "SlintControllerFacades.hpp"

#include "SlintString.hpp"
#include "presentation/UiFormatters.hpp"
#include "utils/AppPaths.hpp"
#include "utils/Logger.hpp"

#include <algorithm>
#include <array>
#include <utility>

using Presentation::NotificationSeverity;

namespace
{
// Both enumerations are persisted by position, so their order never changes.
constexpr std::array sortFields{
	Presentation::TorrentSortField::Queue, Presentation::TorrentSortField::Name,
	Presentation::TorrentSortField::Size, Presentation::TorrentSortField::Progress,
	Presentation::TorrentSortField::Status, Presentation::TorrentSortField::DownloadRate,
	Presentation::TorrentSortField::UploadRate, Presentation::TorrentSortField::Eta,
	Presentation::TorrentSortField::Seeds, Presentation::TorrentSortField::Peers,
	Presentation::TorrentSortField::Ratio};

TorrentSort toSort(Presentation::TorrentSortField field)
{
	const auto found = std::find(sortFields.begin(), sortFields.end(), field);
	return found == sortFields.end() ? TorrentSort::Queue
		: static_cast<TorrentSort>(std::distance(sortFields.begin(), found));
}

// The largest values matter most, except for the remaining time.
bool startsAscending(Presentation::TorrentSortField field)
{
	using Presentation::TorrentSortField;
	return field == TorrentSortField::Queue || field == TorrentSortField::Name || field == TorrentSortField::Status
		|| field == TorrentSortField::Eta;
}

::TorrentCommand toCommand(UiTorrentCommand command)
{
	switch (command)
	{
	case UiTorrentCommand::Pause: return ::TorrentCommand::Pause;
	case UiTorrentCommand::Resume: return ::TorrentCommand::Resume;
	case UiTorrentCommand::ForceStart: return ::TorrentCommand::ForceStart;
	case UiTorrentCommand::ForceRecheck: return ::TorrentCommand::ForceRecheck;
	case UiTorrentCommand::QueueUp: return ::TorrentCommand::MoveQueueUp;
	case UiTorrentCommand::QueueDown: return ::TorrentCommand::MoveQueueDown;
	case UiTorrentCommand::ForceReannounce: return ::TorrentCommand::ForceReannounce;
	}
	return ::TorrentCommand::Resume;
}

TorrentRemovalMode toRemovalMode(RemovalMode mode)
{
	switch (mode)
	{
	case RemovalMode::DeleteData: return TorrentRemovalMode::DeleteData;
	case RemovalMode::DeleteSource: return TorrentRemovalMode::DeleteSourceTorrent;
	case RemovalMode::DeleteDataAndSource: return TorrentRemovalMode::DeleteDataAndSourceTorrent;
	case RemovalMode::KeepFiles: break;
	}
	return TorrentRemovalMode::KeepAllFiles;
}

std::string countOf(std::size_t count)
{
	return std::to_string(count) + (count == 1 ? " torrent" : " torrents");
}

Presentation::SearchSortField toSearchSort(SearchSort field)
{
	switch (field)
	{
	case SearchSort::Name: return Presentation::SearchSortField::Name;
	case SearchSort::Size: return Presentation::SearchSortField::Size;
	case SearchSort::Seeders: return Presentation::SearchSortField::Seeders;
	case SearchSort::Leechers: return Presentation::SearchSortField::Leechers;
	case SearchSort::Published: return Presentation::SearchSortField::Published;
	case SearchSort::Relevance: break;
	}
	return Presentation::SearchSortField::Relevance;
}

Presentation::UiNotification copyNotification(const Result &result, const char *title)
{
	return result ? Presentation::UiNotification{NotificationSeverity::Success, title}
		: Presentation::UiNotification{NotificationSeverity::Error, "Nothing was copied", result.message};
}
} // namespace

namespace SlintUi
{
TorrentUiController::TorrentUiController(Presentation::TorrentListPresenter &presenter,
	Presentation::TorrentDetailsPresenter &detailsPresenter, MainWindow &window,
	std::function<void()> changed, std::function<void()> layoutChanged, Notify notify)
	: presenter_(presenter), detailsPresenter_(detailsPresenter), window_(window), changed_(std::move(changed)),
	  layoutChanged_(std::move(layoutChanged)), notify_(std::move(notify))
{
}

void TorrentUiController::notify(NotificationSeverity severity, std::string title, std::string message)
{
	if (notify_)
		notify_(Presentation::UiNotification{severity, std::move(title), std::move(message)});
}

void TorrentUiController::select(const std::string &id, bool toggle, bool range)
{
	presenter_.selectVisibleId(id, toggle, range);
	changed_();
}

void TorrentUiController::selectAll()
{
	presenter_.selectAllVisible();
	changed_();
}

void TorrentUiController::clearSelection()
{
	presenter_.clearSelection();
	changed_();
}

void TorrentUiController::moveSelection(int offset, bool extend)
{
	const int row = presenter_.moveSelection(offset, extend);
	if (row < 0)
		return;
	changed_();
	const auto &store = window_.global<TorrentStore>();
	store.set_reveal_row(row);
	store.set_reveal_request(++revealRequest_);
}

void TorrentUiController::setCategory(TorrentCategory category)
{
	presenter_.setCategoryFilter(static_cast<int>(category));
	window_.global<TorrentStore>().set_category(static_cast<TorrentCategory>(presenter_.categoryFilter()));
	changed_();
}

void TorrentUiController::setTextFilter(const std::string &filter)
{
	presenter_.setTextFilter(filter);
	changed_();
}

void TorrentUiController::sortBy(TorrentSort field)
{
	const auto index = static_cast<std::size_t>(field);
	if (index >= sortFields.size())
		return;
	const auto selected = sortFields[index];
	presenter_.setSort(selected, selected == presenter_.sortField() ? !presenter_.sortAscending() : startsAscending(selected));
	showSort();
	layoutChanged_();
	changed_();
}

void TorrentUiController::restoreSort(int field, bool ascending)
{
	const auto index = static_cast<std::size_t>(std::clamp(field, 0, static_cast<int>(sortFields.size()) - 1));
	presenter_.setSort(sortFields[index], ascending);
	showSort();
}

void TorrentUiController::showSort()
{
	const auto &store = window_.global<TorrentStore>();
	store.set_sort(toSort(presenter_.sortField()));
	store.set_sort_ascending(presenter_.sortAscending());
}

void TorrentUiController::reportFailures(const std::string &title, const Presentation::TorrentBatchResult &result)
{
	if (result.failures.empty())
		return;
	const bool partial = result.succeeded > 0;
	std::string message = result.failures.front().message;
	if (result.requested > 1)
	{
		constexpr std::size_t shownFailures = 3;
		message = countOf(result.failures.size()) + " out of " + std::to_string(result.requested) + ":";
		for (std::size_t index = 0; index < result.failures.size() && index < shownFailures; ++index)
		{
			const auto &failure = result.failures[index];
			message += "\n" + (failure.name.empty() ? std::string() : failure.name + ": ") + failure.message;
		}
		if (result.failures.size() > shownFailures)
			message += "\nand " + std::to_string(result.failures.size() - shownFailures) + " more";
	}
	notify(partial ? NotificationSeverity::Warning : NotificationSeverity::Error, title, message);
}

void TorrentUiController::runOn(const std::vector<std::string> &ids, ::TorrentCommand command)
{
	if (ids.empty())
		return;
	// The list shows the outcome, so only failures need a message.
	reportFailures("The command failed", presenter_.executeCommand(ids, command));
	changed_();
}

void TorrentUiController::run(UiTorrentCommand command)
{
	runOn(presenter_.selectedIds(), toCommand(command));
}

void TorrentUiController::togglePaused(const std::string &id)
{
	if (const auto row = presenter_.findRowById(id))
		runOn({id}, row->paused ? ::TorrentCommand::Resume : ::TorrentCommand::Pause);
}

void TorrentUiController::pauseAll()
{
	runOn(presenter_.allIds(), ::TorrentCommand::Pause);
}

void TorrentUiController::resumeAll()
{
	runOn(presenter_.allIds(), ::TorrentCommand::Resume);
}

void TorrentUiController::setDialogSubject(const std::vector<std::string> &ids)
{
	constexpr std::size_t shownNames = 3;
	std::string subject;
	for (std::size_t index = 0; index < ids.size() && index < shownNames; ++index)
	{
		const auto row = presenter_.findRowById(ids[index]);
		if (index > 0)
			subject += '\n';
		subject += row ? row->name : ids[index];
	}
	if (ids.size() > shownNames)
		subject += "\nand " + std::to_string(ids.size() - shownNames) + " more";
	const auto &dialog = window_.global<DialogStore>();
	dialog.set_subject(toSharedString(subject));
	dialog.set_subject_count(static_cast<int>(ids.size()));
	dialog.set_message(slint::SharedString());
}

void TorrentUiController::askRemove()
{
	dialogIds_ = presenter_.selectedIds();
	if (dialogIds_.empty())
		return;
	setDialogSubject(dialogIds_);
	window_.global<DialogStore>().set_open(DialogKind::RemoveTorrents);
}

void TorrentUiController::confirmRemove(RemovalMode mode)
{
	window_.global<DialogStore>().set_open(DialogKind::None);
	const auto ids = std::exchange(dialogIds_, {});
	if (ids.empty())
		return;
	const auto result = presenter_.removeTorrents(ids, toRemovalMode(mode));
	if (result.success())
		notify(NotificationSeverity::Success, ids.size() == 1 ? "Torrent removed" : countOf(ids.size()) + " removed");
	else
		reportFailures("Not everything was removed", result);
	changed_();
}

void TorrentUiController::askMove()
{
	dialogIds_ = presenter_.selectedIds();
	if (dialogIds_.empty() || !usePrimarySelection())
		return;
	setDialogSubject(dialogIds_);
	const auto details = detailsPresenter_.buildGeneral();
	const auto &dialog = window_.global<DialogStore>();
	dialog.set_directory(details ? toSharedString(details->savePath) : slint::SharedString());
	dialog.set_open(DialogKind::MoveData);
}

void TorrentUiController::confirmMove()
{
	const auto &dialog = window_.global<DialogStore>();
	const Result result = presenter_.moveTorrents(dialogIds_, toStdString(dialog.get_directory()));
	if (!result)
	{
		dialog.set_message_level(NoticeLevel::Error);
		dialog.set_message(toSharedString(result.message));
		return;
	}
	dialogIds_.clear();
	dialog.set_open(DialogKind::None);
	notify(NotificationSeverity::Info, "Moving the data", "You will be told when it is done.");
}

bool TorrentUiController::usePrimarySelection()
{
	const auto hash = presenter_.hashForId(presenter_.selectedId());
	if (hash)
		detailsPresenter_.setSelectedTorrent(hash);
	return hash.has_value();
}

void TorrentUiController::copyMagnet()
{
	if (usePrimarySelection())
		notify_(copyNotification(detailsPresenter_.copyMagnetUri(), "Magnet link copied"));
}

void TorrentUiController::openFolder()
{
	openFolderOf(presenter_.selectedId());
}

void TorrentUiController::openFolderOf(const std::string &id)
{
	const auto hash = presenter_.hashForId(id);
	if (!hash)
		return;
	const auto previous = detailsPresenter_.selectedTorrent();
	detailsPresenter_.setSelectedTorrent(hash);
	const Result result = detailsPresenter_.openContainingFolder();
	detailsPresenter_.setSelectedTorrent(previous);
	if (!result)
		notify(NotificationSeverity::Error, "The folder could not be opened", result.message);
}

SearchUiController::SearchUiController(Presentation::SearchPresenter &presenter, MainWindow &window,
	std::function<void()> changed, Notify notify)
	: presenter_(presenter), window_(window), changed_(std::move(changed)), notify_(std::move(notify))
{
}

const TorrentSearchResult *SearchUiController::find(const std::string &id) const
{
	for (const auto *results : {&presenter_.results(), &presenter_.favorites()})
		for (const auto &result : *results)
			if ((result.infoHash.empty() ? result.magnetUri : result.infoHash) == id)
				return &result;
	return nullptr;
}

void SearchUiController::execute(const std::string &query)
{
	const auto first = query.find_first_not_of(" \t");
	if (first == std::string::npos)
		return;
	const Result result = presenter_.startSearch(query.substr(first, query.find_last_not_of(" \t") - first + 1));
	changed_();
	if (!result && notify_)
		notify_({NotificationSeverity::Error, "The search did not start", result.message});
}

void SearchUiController::cancel()
{
	presenter_.cancel();
	changed_();
}

void SearchUiController::loadMore()
{
	const Result result = presenter_.loadMore();
	changed_();
	if (!result && notify_)
		notify_({NotificationSeverity::Warning, "No more results", result.message});
}

void SearchUiController::sortBy(SearchSort field)
{
	presenter_.sortBy(toSearchSort(field));
	changed_();
}

void SearchUiController::toggleFavorite(const std::string &id)
{
	if (const auto *result = find(id))
	{
		if (presenter_.isFavorite(result->infoHash))
			presenter_.removeFavorite(result->infoHash);
		else
			presenter_.addFavorite(*result);
		changed_();
	}
}

void SearchUiController::removeFavorite(const std::string &id)
{
	presenter_.removeFavorite(id);
	changed_();
}

void SearchUiController::copyMagnet(const std::string &id)
{
	if (const auto *result = find(id); result && notify_)
		notify_(copyNotification(Utils::SystemUtils::copyToClipboard(result->magnetUri), "Magnet link copied"));
}

void SearchUiController::clearHistory()
{
	presenter_.clearHistory();
	changed_();
}

DetailsUiController::DetailsUiController(Presentation::TorrentDetailsPresenter &presenter, MainWindow &window,
	std::function<void()> changed, std::function<void()> layoutChanged, Notify notify)
	: presenter_(presenter), window_(window), changed_(std::move(changed)), layoutChanged_(std::move(layoutChanged)),
	  notify_(std::move(notify))
{
}

void DetailsUiController::notify(NotificationSeverity severity, std::string title, std::string message)
{
	if (notify_)
		notify_(Presentation::UiNotification{severity, std::move(title), std::move(message)});
}

void DetailsUiController::finish(const Result &result, const char *failureTitle)
{
	if (!result)
		notify(NotificationSeverity::Error, failureTitle, result.message);
	changed_();
}

void DetailsUiController::selectTab(DetailsTab tab)
{
	window_.global<DetailsStore>().set_tab(tab);
	layoutChanged_();
	changed_();
}

void DetailsUiController::previewFile(int fileIndex)
{
	finish(presenter_.previewFile(fileIndex), "The file could not be played");
}

void DetailsUiController::preview()
{
	previewDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	poll();
}

void DetailsUiController::poll()
{
	if (previewDeadline_ == std::chrono::steady_clock::time_point{})
		return;
	const Result result = presenter_.previewLargestMediaFile();
	// The list of files is read by a worker the first time it is needed.
	if (!result && result.retryable && std::chrono::steady_clock::now() < previewDeadline_)
		return;
	previewDeadline_ = {};
	finish(result, "Nothing can be played");
}

void DetailsUiController::setFilePriority(int fileIndex, int priority)
{
	finish(presenter_.setFilePriority(fileIndex, priority), "The priority did not change");
}

void DetailsUiController::setAllPriorities(int priority)
{
	finish(presenter_.setAllFilePriorities(priority), "The priorities did not change");
}

void DetailsUiController::copyText(const std::string &text)
{
	if (notify_)
		notify_(copyNotification(Utils::SystemUtils::copyToClipboard(text), "Copied"));
}

void DetailsUiController::askTracker()
{
	const auto &dialog = window_.global<DialogStore>();
	dialog.set_tracker_url(slint::SharedString());
	dialog.set_message(slint::SharedString());
	dialog.set_open(DialogKind::AddTracker);
}

void DetailsUiController::confirmTracker()
{
	const auto &dialog = window_.global<DialogStore>();
	const Result result = presenter_.addTracker(toStdString(dialog.get_tracker_url()));
	if (!result)
	{
		dialog.set_message_level(NoticeLevel::Error);
		dialog.set_message(toSharedString(result.message));
		return;
	}
	dialog.set_open(DialogKind::None);
	changed_();
}

void DetailsUiController::removeTracker(const std::string &url)
{
	finish(presenter_.removeTracker(url), "The tracker was not removed");
}

void DetailsUiController::applyLimits(const std::string &downloadLimit, const std::string &uploadLimit)
{
	int download = 0;
	int upload = 0;
	const Result downloadResult = Presentation::UiFormatters::parseSpeedLimit(downloadLimit, download);
	const Result uploadResult = Presentation::UiFormatters::parseSpeedLimit(uploadLimit, upload);
	const auto &store = window_.global<DetailsStore>();
	store.set_download_limit_error(downloadResult ? slint::SharedString() : toSharedString(downloadResult.message));
	store.set_upload_limit_error(uploadResult ? slint::SharedString() : toSharedString(uploadResult.message));
	if (!downloadResult || !uploadResult)
		return;
	const Result result = presenter_.setSpeedLimits(download, upload);
	if (result)
	{
		store.set_download_limit(toSharedString(Presentation::UiFormatters::formatSpeedLimit(download)));
		store.set_upload_limit(toSharedString(Presentation::UiFormatters::formatSpeedLimit(upload)));
		notify(NotificationSeverity::Success, "Speed limits changed");
	}
	finish(result, "The speed limits did not change");
}

void DetailsUiController::setSequential(bool enabled)
{
	finish(presenter_.setSequentialDownload(enabled), "The download order did not change");
}

LogUiController::LogUiController(Presentation::LogsPresenter &presenter, LogModelAdapter &model, MainWindow &window,
	Notify notify)
	: presenter_(presenter), model_(model), window_(window), notify_(std::move(notify))
{
	showLevels();
}

void LogUiController::showLevels()
{
	const auto &store = window_.global<LogStore>();
	store.set_show_debug(presenter_.levelEnabled(Utils::LogLevel::Debug));
	store.set_show_info(presenter_.levelEnabled(Utils::LogLevel::Info));
	store.set_show_warning(presenter_.levelEnabled(Utils::LogLevel::Warning));
	store.set_show_error(presenter_.levelEnabled(Utils::LogLevel::Error));
	model_.update(presenter_.buildRows());
}

void LogUiController::setLevel(LogLevel level, bool enabled)
{
	presenter_.setLevelEnabled(static_cast<Utils::LogLevel>(static_cast<int>(level)), enabled);
	showLevels();
}

void LogUiController::setTextFilter(const std::string &filter)
{
	presenter_.setTextFilter(filter);
	model_.update(presenter_.buildRows());
}

void LogUiController::clear()
{
	presenter_.clear();
	model_.update({});
}

void LogUiController::exportReport()
{
	std::string error;
	const auto path = Utils::AppPaths::dataDirectory() / "hypertube-diagnostics.txt";
	const bool exported = Utils::Logger::exportDiagnosticsToFile(path, error);
	if (notify_)
		notify_(exported ? Presentation::UiNotification{NotificationSeverity::Success, "Report exported", path.string()}
			: Presentation::UiNotification{NotificationSeverity::Error, "The report was not exported", error});
}

void LogUiController::copy(const std::string &text)
{
	if (notify_)
		notify_(copyNotification(Utils::SystemUtils::copyToClipboard(text), "Entry copied"));
}
} // namespace SlintUi
