#include "presentation/TorrentListPresenter.hpp"

#include "utils/TorrentIdentity.hpp"
#include "presentation/UiFormatters.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace
{
std::string torrentId(const lt::info_hash_t &hash)
{
	return Utils::TorrentIdentity::id(hash);
}

bool lessOrEqual(const Presentation::TorrentRowDto &left, const Presentation::TorrentRowDto &right,
	Presentation::TorrentSortField field)
{
	switch (field)
	{
	case Presentation::TorrentSortField::Queue:
		return left.queuePosition <= right.queuePosition;
	case Presentation::TorrentSortField::Name:
		return left.name <= right.name;
	case Presentation::TorrentSortField::Size:
		return left.sizeBytes <= right.sizeBytes;
	case Presentation::TorrentSortField::Progress:
		return left.progress <= right.progress;
	case Presentation::TorrentSortField::Status:
		return left.stateLabel <= right.stateLabel;
	case Presentation::TorrentSortField::DownloadRate:
		return left.downloadRateBytes <= right.downloadRateBytes;
	case Presentation::TorrentSortField::UploadRate:
		return left.uploadRateBytes <= right.uploadRateBytes;
	case Presentation::TorrentSortField::Eta:
		return left.etaSeconds <= right.etaSeconds;
	case Presentation::TorrentSortField::Ratio:
		return left.ratio <= right.ratio;
	case Presentation::TorrentSortField::Seeds:
		return left.seeds <= right.seeds;
	case Presentation::TorrentSortField::Peers:
		return left.peers <= right.peers;
	}
	return true;
}

std::string withCount(const std::string &text, int count, const char *singular, const char *plural)
{
	return text + " " + std::to_string(count) + " " + (count == 1 ? singular : plural);
}

std::string describeStatus(const Presentation::TorrentRowDto &row, lt::torrent_status::state_t state)
{
	using Presentation::TorrentUiState;
	if (row.error)
		return row.stateLabel;
	if (row.state == TorrentUiState::Queued)
		return row.finished ? "Waiting for its turn to seed" : "Waiting for its turn to download";
	if (row.paused)
		return row.finished ? "Complete, paused" : "Paused";
	if (state == lt::torrent_status::checking_files)
		return "Checking files";
	if (state == lt::torrent_status::checking_resume_data)
		return "Starting";
	if (row.metadataPending)
		return row.peers > 0 ? withCount("Getting the file list from", row.peers, "peer", "peers")
			: "Looking for peers that have the file list";
	if (row.state == TorrentUiState::Downloading)
		return row.peers > 0 ? withCount("Downloading from", row.peers, "peer", "peers") : "Looking for peers";
	if (row.state == TorrentUiState::Seeding)
		return row.peers > 0 ? withCount("Seeding to", row.peers, "peer", "peers") : "Seeding";
	return row.finished ? "Complete" : row.stateLabel;
}
} // namespace

namespace Presentation
{
TorrentListPresenter::TorrentListPresenter(TorrentManager &torrentManager)
	: torrentManager(torrentManager)
{
}

std::string TorrentListPresenter::idForHash(const lt::info_hash_t &hash)
{
	return torrentId(hash);
}

void TorrentListPresenter::setCategoryFilter(int filter)
{
	categoryFilter_ = std::clamp(filter, 0, 7);
	deselectHiddenRows();
}

void TorrentListPresenter::setTextFilter(std::string filter)
{
	textFilter_ = std::move(filter);
	deselectHiddenRows();
}

void TorrentListPresenter::deselectHiddenRows()
{
	if (selectedIds_.empty())
		return;
	// A command must not reach a torrent that the user can no longer see.
	const auto rows = buildRows();
	std::unordered_set<std::string> visible;
	for (const auto &row : rows)
		visible.insert(row.id);
	std::erase_if(selectedIds_, [&visible](const std::string &id) { return !visible.contains(id); });
	std::erase_if(selectedIdSet_, [&visible](const std::string &id) { return !visible.contains(id); });
	if (!isSelected(selectionAnchorId_))
		selectionAnchorId_.clear();
	choosePrimaryFromSelection(rows);
}

void TorrentListPresenter::setSort(TorrentSortField field, bool ascending)
{
	sortField_ = field;
	sortAscending_ = ascending;
}

void TorrentListPresenter::setSelectedId(std::string id)
{
	selectedId_ = std::move(id);
	selectedIds_.clear();
	selectedIdSet_.clear();
	if (!selectedId_.empty())
	{
		selectedIds_.push_back(selectedId_);
		selectedIdSet_.insert(selectedId_);
	}
	selectionAnchorId_ = selectedId_;
}

bool TorrentListPresenter::isSelected(const std::string &id) const
{
	return selectedIdSet_.contains(id);
}

void TorrentListPresenter::choosePrimaryFromSelection(const std::vector<TorrentRowDto> &visibleRows)
{
	if (selectedIds_.empty())
	{
		selectedId_.clear();
		return;
	}

	for (const auto &row : visibleRows)
	{
		if (row.id == selectedId_ && isSelected(row.id))
			return;
	}
	for (const auto &row : visibleRows)
	{
		if (isSelected(row.id))
		{
			selectedId_ = row.id;
			return;
		}
	}
	if (!isSelected(selectedId_))
		selectedId_ = selectedIds_.front();
}

void TorrentListPresenter::reconcileSelection()
{
	ensurePresentationCurrent();
	selectedIds_.erase(std::remove_if(selectedIds_.begin(), selectedIds_.end(), [this](const std::string &id)
	{
		return hashesById_.find(id) == hashesById_.end();
	}), selectedIds_.end());
	selectedIdSet_.clear();
	selectedIdSet_.insert(selectedIds_.begin(), selectedIds_.end());
	if (selectedIds_.empty())
	{
		selectedId_.clear();
		selectionAnchorId_.clear();
		return;
	}
	if (!isSelected(selectedId_))
		selectedId_ = selectedIds_.front();
	if (selectionAnchorId_.empty() || hashesById_.find(selectionAnchorId_) == hashesById_.end())
		selectionAnchorId_ = selectedId_;
}

void TorrentListPresenter::selectVisibleId(const std::string &id, bool toggle, bool range)
{
	const auto rows = buildRows();
	const auto clicked = std::find_if(rows.begin(), rows.end(), [&id](const TorrentRowDto &row) { return row.id == id; });
	if (clicked == rows.end())
		return;

	if (range && !selectionAnchorId_.empty())
	{
		const auto anchor = std::find_if(rows.begin(), rows.end(), [this](const TorrentRowDto &row)
		{
			return row.id == selectionAnchorId_;
		});
		if (anchor != rows.end())
		{
			const auto first = static_cast<std::ptrdiff_t>(std::distance(rows.begin(), anchor));
			const auto last = static_cast<std::ptrdiff_t>(std::distance(rows.begin(), clicked));
			const auto begin = std::min(first, last);
			const auto end = std::max(first, last);
			selectedIds_.clear();
			selectedIdSet_.clear();
			for (auto index = begin; index <= end; ++index)
			{
				const auto &rowId = rows[static_cast<std::size_t>(index)].id;
				selectedIds_.push_back(rowId);
				selectedIdSet_.insert(rowId);
			}
			selectedId_ = id;
			return;
		}
	}

	if (toggle)
	{
		const auto found = std::find(selectedIds_.begin(), selectedIds_.end(), id);
		if (found == selectedIds_.end())
		{
			selectedIds_.push_back(id);
			selectedIdSet_.insert(id);
		}
		else
		{
			selectedIds_.erase(found);
			selectedIdSet_.erase(id);
		}
	}
	else
	{
		selectedIds_.assign(1, id);
		selectedIdSet_.clear();
		selectedIdSet_.insert(id);
	}
	selectedId_ = id;
	choosePrimaryFromSelection(rows);
	selectionAnchorId_ = id;
}

void TorrentListPresenter::selectAllVisible()
{
	const auto rows = buildRows();
	selectedIds_.clear();
	selectedIdSet_.clear();
	selectedIds_.reserve(rows.size());
	selectedIdSet_.reserve(rows.size());
	for (const auto &row : rows)
	{
		selectedIds_.push_back(row.id);
		selectedIdSet_.insert(row.id);
	}
	if (selectedIds_.empty())
	{
		selectedId_.clear();
		selectionAnchorId_.clear();
		return;
	}
	if (!isSelected(selectedId_))
		selectedId_ = selectedIds_.front();
	selectionAnchorId_ = selectedId_;
}

int TorrentListPresenter::moveSelection(int offset, bool extend)
{
	const auto rows = buildRows();
	if (rows.empty())
		return -1;
	const auto last = static_cast<std::ptrdiff_t>(rows.size()) - 1;
	const auto current = std::find_if(rows.begin(), rows.end(), [this](const TorrentRowDto &row) { return row.id == selectedId_; });
	// Without a visible selection, start from the end the user is coming from.
	const std::ptrdiff_t target = current == rows.end() ? (offset >= 0 ? 0 : last)
		: std::clamp<std::ptrdiff_t>(std::distance(rows.begin(), current) + offset, 0, last);
	selectVisibleId(rows[static_cast<std::size_t>(target)].id, false, extend);
	return static_cast<int>(target);
}

bool TorrentListPresenter::selectionPaused()
{
	ensurePresentationCurrent();
	return !selectedIds_.empty() && std::all_of(selectedIds_.begin(), selectedIds_.end(), [this](const std::string &id)
	{
		const auto found = presentation_.indexById.find(id);
		return found != presentation_.indexById.end() && presentation_.allRows[found->second].paused;
	});
}

std::vector<std::string> TorrentListPresenter::allIds() const
{
	ensurePresentationCurrent();
	std::vector<std::string> ids;
	ids.reserve(presentation_.allRows.size());
	for (const auto &row : presentation_.allRows)
		ids.push_back(row.id);
	return ids;
}

void TorrentListPresenter::clearSelection()
{
	selectedIds_.clear();
	selectedIdSet_.clear();
	selectedId_.clear();
	selectionAnchorId_.clear();
}

const std::vector<TorrentRowDto> &TorrentListPresenter::buildUnfilteredRows()
{
	ensurePresentationCurrent();
	if (!selectedId_.empty() && hashesById_.find(selectedId_) == hashesById_.end())
		selectedId_.clear();
	return presentation_.allRows;
}

void TorrentListPresenter::ensurePresentationCurrent() const
{
	const auto collectionRevision = torrentManager.getTorrentCollectionRevision();
	const auto statusRevision = torrentManager.getStatusRevision();
	if (presentationValid_ && presentation_.collectionRevision == collectionRevision
		&& presentation_.statusRevision == statusRevision)
		return;

	const auto torrents = torrentManager.getTorrentSnapshot();
	const auto statusCache = torrentManager.getStatusCache();
	PresentationSnapshot next;
	next.collectionRevision = collectionRevision;
	next.statusRevision = statusRevision;
	next.allRows.reserve(torrents.size());
	next.hashesById.reserve(torrents.size());

	for (const auto &torrent : torrents)
	{
		// TorrentManager snapshots contain the registered collection identity.
		// The presenter must not query copied libtorrent handles while building
		// UI rows; status availability is represented by statusCache instead.
		const auto id = torrentId(torrent.hash);
		if (id.empty())
			continue;
		next.hashesById.emplace(id, torrent.hash);
		const auto rowIndex = next.allRows.size();
		next.indexById.emplace(id, rowIndex);
		if (!statusCache || statusCache->find(torrent.hash) == statusCache->end())
		{
			TorrentRowDto row;
			row.id = id;
			row.name = !torrent.displayName.empty() ? torrent.displayName : "Loading torrent...";
			row.progress = 0.0f;
			row.progressLabel = UiFormatters::formatProgress(0.0f);
			row.sizeBytes = 0;
			row.sizeLabel = UiFormatters::formatBytes(0);
			row.downloadRateBytes = 0;
			row.uploadRateBytes = 0;
			row.downloadRateLabel = UiFormatters::formatRate(0);
			row.uploadRateLabel = UiFormatters::formatRate(0);
			row.peers = 0;
			row.seeds = 0;
			row.peersLabel = UiFormatters::formatCount(0);
			row.seedsLabel = UiFormatters::formatCount(0);
			row.queuePosition = -1;
			row.paused = false;
			row.active = false;
			row.finished = false;
			row.error = false;
			row.state = TorrentUiState::Other;
			row.stateLabel = "Loading";
			row.statusText = "Loading";
			row.ratioLabel = UiFormatters::formatShareRatio(0.0);
			row.etaSeconds = -1;
			row.etaLabel = UiFormatters::formatEta(-1);
			row.metadataPending = true;
			row.commandsAvailable = true;
			next.allRows.push_back(std::move(row));
			continue;
		}

		const auto &value = statusCache->find(torrent.hash)->second;
		TorrentRowDto row;
		row.id = id;
		row.name = !value.name.empty() ? value.name : (!torrent.displayName.empty() ? torrent.displayName : "Loading torrent...");
		row.progress = std::clamp(value.progress, 0.0f, 1.0f);
		row.progressLabel = UiFormatters::formatProgress(row.progress);
		row.sizeBytes = value.total_wanted;
		row.sizeLabel = UiFormatters::formatBytes(row.sizeBytes);
		row.downloadRateBytes = value.download_payload_rate;
		row.uploadRateBytes = value.upload_payload_rate;
		row.downloadRateLabel = UiFormatters::formatRate(row.downloadRateBytes);
		row.uploadRateLabel = UiFormatters::formatRate(row.uploadRateBytes);
		row.peers = value.num_peers;
		row.seeds = value.num_seeds;
		row.peersLabel = UiFormatters::formatCount(row.peers);
		row.seedsLabel = UiFormatters::formatCount(row.seeds);
		using QueuePosition = std::remove_cv_t<decltype(value.queue_position)>;
		const int queuePosition = static_cast<int>(static_cast<typename QueuePosition::underlying_type>(value.queue_position));
		row.queuePosition = queuePosition < 0 ? -1 : queuePosition + 1;
		// libtorrent pauses queued torrents too. Only the ones it will not start
		// again by itself are paused for the user.
		const bool stopped = (value.flags & lt::torrent_flags::paused) != lt::torrent_flags_t{};
		const bool managed = (value.flags & lt::torrent_flags::auto_managed) != lt::torrent_flags_t{};
		row.paused = stopped && !managed;
		row.ratio = TorrentManager::shareRatio(value);
		row.ratioLabel = UiFormatters::formatShareRatio(row.ratio);
		row.active = row.downloadRateBytes > 0 || row.uploadRateBytes > 0;
		row.finished = value.is_finished;
		row.error = static_cast<bool>(value.errc);
		row.metadataPending = value.state == lt::torrent_status::downloading_metadata || value.has_metadata == false;
		row.commandsAvailable = true;
		if (row.paused)
			row.state = TorrentUiState::Paused;
		else if (stopped)
			row.state = TorrentUiState::Queued;
		else if (value.state == lt::torrent_status::seeding)
			row.state = TorrentUiState::Seeding;
		else if (row.finished)
			row.state = TorrentUiState::Completed;
		else if (value.state == lt::torrent_status::downloading || value.state == lt::torrent_status::downloading_metadata)
			row.state = TorrentUiState::Downloading;
		else
			row.state = TorrentUiState::Other;
		row.stateLabel = row.error ? value.errc.message() : row.state == TorrentUiState::Queued ? "Queued"
			: UiFormatters::torrentStateToString(static_cast<int>(value.state), row.paused, row.finished);
		row.statusText = describeStatus(row, value.state);
		if (value.state == lt::torrent_status::downloading && row.downloadRateBytes > 0)
		{
			const auto remaining = std::max<std::int64_t>(0, value.total_wanted - value.total_wanted_done);
			row.etaSeconds = remaining / row.downloadRateBytes;
		}
		row.etaLabel = UiFormatters::formatEta(row.etaSeconds);

		next.allRows.push_back(std::move(row));
	}

	// The counts and the filter share one definition of each category.
	for (const auto &row : next.allRows)
	{
		for (std::size_t category = 0; category < next.categoryCounts.size(); ++category)
			next.categoryCounts[category] += matchesCategory(row, static_cast<int>(category)) ? 1 : 0;
	}

	presentation_ = std::move(next);
	hashesById_ = presentation_.hashesById;
	presentationValid_ = true;
}

bool TorrentListPresenter::matchesCategory(const TorrentRowDto &row, int filter)
{
	switch (filter)
	{
	case 0:
		return true;
	case 1:
		return row.state == TorrentUiState::Downloading || (row.state == TorrentUiState::Queued && !row.finished);
	case 2:
		return row.state == TorrentUiState::Seeding || (row.state == TorrentUiState::Queued && row.finished);
	case 3:
		// A seeding torrent is complete too.
		return row.state == TorrentUiState::Completed || row.state == TorrentUiState::Seeding
			|| (row.state == TorrentUiState::Queued && row.finished);
	case 4:
		return row.state == TorrentUiState::Paused;
	case 5:
		return row.active;
	case 6:
		return !row.active;
	case 7:
		return row.error;
	default:
		return true;
	}
}

bool TorrentListPresenter::matchesCategory(const TorrentRowDto &row) const
{
	return matchesCategory(row, categoryFilter_);
}

bool TorrentListPresenter::matchesTextFilter(const TorrentRowDto &row) const
{
	if (textFilter_.empty())
		return true;

	std::string name = row.name;
	std::string state = row.stateLabel;
	std::string filter = textFilter_;
	auto lowercase = [](std::string &value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character)
		{
			return static_cast<char>(std::tolower(character));
		});
	};
	lowercase(name);
	lowercase(state);
	lowercase(filter);
	return name.find(filter) != std::string::npos || state.find(filter) != std::string::npos;
}

std::vector<TorrentRowDto> TorrentListPresenter::buildRows()
{
	auto rows = buildUnfilteredRows();
	reconcileSelection();
	rows.erase(std::remove_if(rows.begin(), rows.end(), [this](const TorrentRowDto &row)
	{
		return !matchesCategory(row) || !matchesTextFilter(row);
	}), rows.end());

	std::stable_sort(rows.begin(), rows.end(), [this](const TorrentRowDto &left, const TorrentRowDto &right)
	{
		const bool less = lessOrEqual(left, right, sortField_);
		const bool greater = lessOrEqual(right, left, sortField_);
		if (less == greater)
			return left.id < right.id;
		return sortAscending_ ? less : greater;
	});
	for (auto &row : rows)
		row.selected = isSelected(row.id);
	return rows;
}

std::optional<TorrentRowDto> TorrentListPresenter::findRowById(const std::string &id)
{
	if (id.empty())
		return std::nullopt;

	ensurePresentationCurrent();

	const auto found = presentation_.indexById.find(id);
	if (found == presentation_.indexById.end())
		return std::nullopt;

	return presentation_.allRows[found->second];
}

std::vector<CategoryDto> TorrentListPresenter::buildCategories()
{
	ensurePresentationCurrent();

	const std::array<const char *, 8> labels = {
		"All torrents", "Downloading", "Seeding", "Completed", "Paused", "Active", "Inactive", "With errors"};
	std::vector<CategoryDto> categories;
	categories.reserve(labels.size());
	for (int id = 0; id < static_cast<int>(labels.size()); ++id)
	{
		CategoryDto category{id, labels[static_cast<std::size_t>(id)], presentation_.categoryCounts[static_cast<std::size_t>(id)]};
		categories.push_back(std::move(category));
	}
	return categories;
}

std::optional<lt::info_hash_t> TorrentListPresenter::hashForId(const std::string &id) const
{
	ensurePresentationCurrent();
	const auto found = hashesById_.find(id);
	if (found != hashesById_.end())
		return found->second;
	return std::nullopt;
}

TorrentAvailabilityInfo TorrentListPresenter::availabilityForId(const std::string &id)
{
	if (!Utils::TorrentIdentity::isValid(id))
		return {TorrentAvailability::InvalidId, {}};
	if (!hashForId(id))
		return {TorrentAvailability::Removed, {}};
	const auto row = findRowById(id);
	if (!row)
		return {TorrentAvailability::LoadingStatus, {}};
	if (row->error)
		return {TorrentAvailability::Error, row->stateLabel};
	if (row->stateLabel.find("metadata") != std::string::npos
		|| row->stateLabel.find("Metadata") != std::string::npos)
		return {TorrentAvailability::MetadataPending, {}};
	if (row->stateLabel == "Loading")
		return {TorrentAvailability::LoadingStatus, {}};
	return {TorrentAvailability::Available, {}};
}

Result TorrentListPresenter::executeCommand(const std::string &id, TorrentCommand command)
{
	const auto hash = hashForId(id);
	if (!hash)
		return availabilityFailure(availabilityForId(id));
	return torrentManager.executeCommand(*hash, command);
}

TorrentBatchResult TorrentListPresenter::executeCommand(const std::vector<std::string> &ids, TorrentCommand command)
{
	TorrentBatchResult result;
	result.requested = ids.size();
	std::vector<lt::info_hash_t> hashes;
	hashes.reserve(ids.size());
	for (const auto &id : ids)
	{
		const auto hash = hashForId(id);
		if (!hash)
		{
			result.failures.push_back({id, availabilityMessage(availabilityForId(id))});
			continue;
		}
		hashes.push_back(*hash);
	}
	auto names = namesOf(ids);
	const auto operations = torrentManager.executeCommand(hashes, command);
	result.succeeded = operations.succeeded;
	for (const auto &failure : operations.failures)
		result.failures.push_back({idForHash(failure.hash), failure.message, names[idForHash(failure.hash)]});
	return result;
}

std::unordered_map<std::string, std::string> TorrentListPresenter::namesOf(const std::vector<std::string> &ids)
{
	ensurePresentationCurrent();
	std::unordered_map<std::string, std::string> names;
	for (const auto &id : ids)
		if (const auto found = presentation_.indexById.find(id); found != presentation_.indexById.end())
			names.emplace(id, presentation_.allRows[found->second].name);
	return names;
}

Result TorrentListPresenter::removeTorrent(const std::string &id, TorrentRemovalMode mode)
{
	const auto hash = hashForId(id);
	if (!hash)
		return availabilityFailure(availabilityForId(id));
	return torrentManager.removeTorrent(*hash, mode);
}

TorrentBatchResult TorrentListPresenter::removeTorrents(const std::vector<std::string> &ids, TorrentRemovalMode mode)
{
	TorrentBatchResult result;
	result.requested = ids.size();
	std::vector<lt::info_hash_t> hashes;
	hashes.reserve(ids.size());
	for (const auto &id : ids)
	{
		const auto hash = hashForId(id);
		if (!hash)
		{
			result.failures.push_back({id, availabilityMessage(availabilityForId(id))});
			continue;
		}
		hashes.push_back(*hash);
	}
	auto names = namesOf(ids);
	const auto operations = torrentManager.removeTorrents(hashes, mode);
	result.succeeded = operations.succeeded;
	for (const auto &failure : operations.failures)
		result.failures.push_back({idForHash(failure.hash), failure.message, names[idForHash(failure.hash)]});
	reconcileSelection();
	return result;
}

Result TorrentListPresenter::moveTorrents(const std::vector<std::string> &ids, const std::string &destination)
{
	Result first = Result::Success();
	for (const auto &id : ids)
	{
		const auto hash = hashForId(id);
		const Result moved = hash ? torrentManager.moveStorage(*hash, destination)
			: Result::Failure(availabilityMessage(availabilityForId(id)), ResultCode::NotFound);
		if (!moved && first)
			first = moved;
	}
	return first;
}
} // namespace Presentation
