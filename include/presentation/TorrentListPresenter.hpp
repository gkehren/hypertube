#pragma once

#include "presentation/UiDtos.hpp"
#include "Result.hpp"
#include "TorrentManager.hpp"
#include "presentation/TorrentAvailability.hpp"

#include <optional>
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Presentation
{
enum class TorrentSortField
{
	Queue,
	Name,
	Size,
	Progress,
	Status,
	DownloadRate,
	UploadRate,
	Eta,
	Seeds,
	Peers,
	Ratio
};

struct TorrentBatchFailure
{
	std::string id;
	std::string message;
	// Kept here because a removed torrent can no longer be looked up. May be empty.
	std::string name;
};

struct TorrentBatchResult
{
	std::size_t requested = 0;
	std::size_t succeeded = 0;
	std::vector<TorrentBatchFailure> failures;

	bool success() const { return failures.empty(); }
};

class TorrentListPresenter
{
public:
	explicit TorrentListPresenter(TorrentManager &torrentManager);

	void setCategoryFilter(int filter);
	int categoryFilter() const { return categoryFilter_; }
	void setTextFilter(std::string filter);
	const std::string &textFilter() const { return textFilter_; }
	void setSort(TorrentSortField field, bool ascending);
	TorrentSortField sortField() const { return sortField_; }
	bool sortAscending() const { return sortAscending_; }
	void setSelectedId(std::string id);
	void selectVisibleId(const std::string &id, bool toggle, bool range);
	void selectAllVisible();
	// Moves the primary selection by some rows and returns the position of the new
	// one, or -1 without rows. Extending keeps the range from the last row chosen
	// on its own.
	int moveSelection(int offset, bool extend);
	void clearSelection();
	// True when nothing in the selection is running or queued.
	bool selectionPaused();
	std::vector<std::string> allIds() const;
	std::size_t totalCount() const { return registrySize(); }
	void reconcileSelection();
	const std::string &selectedId() const { return selectedId_; }
	std::vector<std::string> selectedIds() const { return selectedIds_; }
	bool isSelected(const std::string &id) const;
	std::size_t selectedCount() const { return selectedIds_.size(); }

	std::vector<TorrentRowDto> buildRows();
	std::vector<CategoryDto> buildCategories();
	std::optional<TorrentRowDto> findRowById(const std::string &id);

	Result executeCommand(const std::string &id, TorrentCommand command);
	TorrentBatchResult executeCommand(const std::vector<std::string> &ids, TorrentCommand command);
	Result removeTorrent(const std::string &id, TorrentRemovalMode mode);
	TorrentBatchResult removeTorrents(const std::vector<std::string> &ids, TorrentRemovalMode mode);
	// Starts moving the data of each torrent. Returns the first failure.
	Result moveTorrents(const std::vector<std::string> &ids, const std::string &destination);
	std::optional<lt::info_hash_t> hashForId(const std::string &id) const;
	TorrentAvailabilityInfo availabilityForId(const std::string &id);
	std::size_t registrySize() const { ensurePresentationCurrent(); return hashesById_.size(); }
	std::uint64_t collectionRevision() const { return torrentManager.getTorrentCollectionRevision(); }
	static std::string idForHash(const lt::info_hash_t &hash);

private:
	struct PresentationSnapshot
	{
		std::uint64_t collectionRevision = 0;
		std::uint64_t statusRevision = 0;
		std::vector<TorrentRowDto> allRows;
		std::unordered_map<std::string, std::size_t> indexById;
		std::unordered_map<std::string, lt::info_hash_t> hashesById;
		std::array<int, 8> categoryCounts{};
	};

	TorrentManager &torrentManager;
	int categoryFilter_ = 0;
	TorrentSortField sortField_ = TorrentSortField::Queue;
	bool sortAscending_ = true;
	std::string textFilter_;
	std::string selectedId_;
	mutable std::unordered_map<std::string, lt::info_hash_t> hashesById_;
	std::vector<std::string> selectedIds_;
	std::unordered_set<std::string> selectedIdSet_;
	std::string selectionAnchorId_;
	mutable PresentationSnapshot presentation_;
	mutable bool presentationValid_ = false;

	const std::vector<TorrentRowDto> &buildUnfilteredRows();
	void ensurePresentationCurrent() const;
	static bool matchesCategory(const TorrentRowDto &row, int filter);
	bool matchesCategory(const TorrentRowDto &row) const;
	bool matchesTextFilter(const TorrentRowDto &row) const;
	void choosePrimaryFromSelection(const std::vector<TorrentRowDto> &visibleRows);
	void deselectHiddenRows();
	// Names by id, read before a command that may remove the torrents.
	std::unordered_map<std::string, std::string> namesOf(const std::vector<std::string> &ids);
};
} // namespace Presentation
