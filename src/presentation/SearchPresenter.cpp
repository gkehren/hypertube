#include "presentation/SearchPresenter.hpp"

#include "presentation/UiFormatters.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace
{
std::string lowercase(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
		return static_cast<char>(std::tolower(character));
	});
	return value;
}

void sortRows(std::vector<Presentation::SearchResultDto> &rows, Presentation::SearchSortField field, bool ascending)
{
	using Presentation::SearchResultDto;
	using Presentation::SearchSortField;
	const auto order = [&rows, ascending](auto key)
	{
		std::stable_sort(rows.begin(), rows.end(), [ascending, key](const SearchResultDto &left, const SearchResultDto &right) {
			return ascending ? key(left) < key(right) : key(right) < key(left);
		});
	};
	switch (field)
	{
	case SearchSortField::Relevance: break;
	case SearchSortField::Name: order([](const SearchResultDto &row) { return lowercase(row.name); }); break;
	case SearchSortField::Size: order([](const SearchResultDto &row) { return row.sizeBytes; }); break;
	case SearchSortField::Seeders: order([](const SearchResultDto &row) { return row.seeders; }); break;
	case SearchSortField::Leechers: order([](const SearchResultDto &row) { return row.leechers; }); break;
	case SearchSortField::Published: order([](const SearchResultDto &row) { return row.createdUnix; }); break;
	}
}
} // namespace

namespace Presentation
{
SearchPresenter::SearchPresenter(SearchEngine &searchEngine)
	: searchEngine(searchEngine)
{
}

Result SearchPresenter::startSearch(const std::string &query)
{
	if (query.empty())
		return Result::Failure("Search query cannot be empty", ResultCode::InvalidInput);
	if (isSearching())
		return Result::Failure("A search is already in progress", ResultCode::Busy, true);

	uint64_t requestId = 0;
	const Result result = searchEngine.startSearch(SearchQuery(query), requestId);
	if (!result)
		return result;

	currentQuery_ = query;
	nextToken_.clear();
	results_.clear();
	hasMore_ = true;
	loadingMore_ = false;
	activeRequestId_ = requestId;
	stateMessage_.clear();
	state_ = SearchState::Loading;
	++revision_;
	return Result::Success();
}

Result SearchPresenter::loadMore()
{
	if (isSearching() || currentQuery_.empty() || nextToken_.empty() || !hasMore_)
		return Result::Failure("There are no more search results to load", ResultCode::Unavailable);

	uint64_t requestId = 0;
	const Result result = searchEngine.startSearch(SearchQuery(currentQuery_, 0, nextToken_), requestId);
	if (!result)
		return result;
	activeRequestId_ = requestId;
	loadingMore_ = true;
	state_ = SearchState::Loading;
	stateMessage_.clear();
	++revision_;
	return Result::Success();
}

void SearchPresenter::cancel()
{
	if (isSearching())
		searchEngine.cancelCurrentSearch();
}

void SearchPresenter::clearHistory()
{
	searchEngine.clearSearchHistory();
	++revision_;
}

void SearchPresenter::update()
{
	if (favoritesRevision_ != searchEngine.getFavoritesRevision())
	{
		favorites_ = searchEngine.getFavorites();
		favoritesRevision_ = searchEngine.getFavoritesRevision();
		++revision_;
	}

	const auto completion = searchEngine.takeCompletedSearch();
	if (!completion || completion->requestId != activeRequestId_)
		return;

	loadingMore_ = false;
	if (!completion->result)
	{
		if (completion->result.code == ResultCode::Cancelled)
		{
			state_ = SearchState::Cancelled;
			stateMessage_ = "The search was stopped.";
		}
		else
		{
			state_ = SearchState::Failed;
			stateMessage_ = completion->result.message;
		}
		++revision_;
		return;
	}

	nextToken_ = completion->response.nextToken;
	hasMore_ = completion->response.hasMore && !nextToken_.empty();
	mergeUnique(completion->response.torrents);
	if (results_.empty())
	{
		state_ = SearchState::Empty;
		stateMessage_ = "No torrent found";
	}
	else
	{
		state_ = SearchState::Results;
		stateMessage_.clear();
	}
	++revision_;
}

void SearchPresenter::mergeUnique(std::vector<TorrentSearchResult> incoming)
{
	for (auto &result : incoming)
	{
		const auto duplicate = std::find_if(results_.begin(), results_.end(), [&result](const TorrentSearchResult &existing)
		{
			return !result.infoHash.empty() && result.infoHash == existing.infoHash;
		});
		if (duplicate == results_.end())
			results_.push_back(std::move(result));
	}
}

SearchResultDto SearchPresenter::toDto(const TorrentSearchResult &result, bool favorite)
{
	SearchResultDto dto;
	dto.id = result.infoHash.empty() ? result.magnetUri : result.infoHash;
	dto.name = result.name;
	dto.sizeBytes = static_cast<std::int64_t>(result.sizeBytes);
	dto.sizeLabel = UiFormatters::formatBytes(dto.sizeBytes);
	dto.seeders = result.seeders;
	dto.leechers = result.leechers;
	dto.seedersLabel = UiFormatters::formatCount(result.seeders);
	dto.leechersLabel = UiFormatters::formatCount(result.leechers);
	dto.ratioLabel = UiFormatters::formatRatio(result.seeders, result.leechers);
	dto.completed = result.completed;
	dto.completedLabel = UiFormatters::formatCount(result.completed);
	dto.createdUnix = result.createdUnix;
	dto.createdLabel = result.createdUnix > 0 ? UiFormatters::formatUnixDate(result.createdUnix) : "–";
	dto.lastSeenLabel = UiFormatters::formatUnixDate(result.scrapedDate);
	dto.category = result.category;
	dto.magnetUri = result.magnetUri;
	dto.favorite = favorite;
	return dto;
}

std::vector<SearchResultDto> SearchPresenter::buildResultRows(bool favorites)
{
	if (favorites && favoritesRevision_ != searchEngine.getFavoritesRevision())
	{
		favorites_ = searchEngine.getFavorites();
		favoritesRevision_ = searchEngine.getFavoritesRevision();
	}
	const auto &source = favorites ? favorites_ : results_;
	const auto favoriteHashes = favorites ? std::unordered_set<std::string>{} : searchEngine.getFavoriteHashesSet();

	std::vector<SearchResultDto> rows;
	rows.reserve(source.size());
	for (const auto &result : source)
	{
		const bool isFav = favorites || (favoriteHashes.find(result.infoHash) != favoriteHashes.end());
		rows.push_back(toDto(result, isFav));
		rows.back().added = knownHashes_.contains(lowercase(result.infoHash));
	}
	if (!favorites)
		sortRows(rows, sortField_, sortAscending_);
	return rows;
}

void SearchPresenter::sortBy(SearchSortField field)
{
	const bool startsAscending = field == SearchSortField::Name;
	if (field != sortField_)
	{
		sortField_ = field;
		sortAscending_ = startsAscending;
	}
	else if (sortAscending_ == startsAscending)
		sortAscending_ = !startsAscending;
	else
	{
		sortField_ = SearchSortField::Relevance;
		sortAscending_ = false;
	}
	++revision_;
}

void SearchPresenter::setKnownHashes(std::unordered_set<std::string> hashes)
{
	if (hashes == knownHashes_)
		return;
	knownHashes_ = std::move(hashes);
	++revision_;
}

void SearchPresenter::addFavorite(const TorrentSearchResult &result)
{
	searchEngine.addToFavorites(result);
	favoritesRevision_ = 0;
	++revision_;
}

void SearchPresenter::removeFavorite(const std::string &infoHash)
{
	searchEngine.removeFromFavorites(infoHash);
	favoritesRevision_ = 0;
	++revision_;
}

bool SearchPresenter::isFavorite(const std::string &infoHash) const
{
	return searchEngine.isFavorite(infoHash);
}
} // namespace Presentation
