#include "SlintModelAdapter.hpp"
#include "SlintString.hpp"

#include <string>

SlintModelAdapter::SlintModelAdapter()
	: model_(std::make_shared<Model>())
{
}

TorrentState SlintModelAdapter::toState(const Presentation::TorrentRowDto &row)
{
	if (row.error)
		return TorrentState::Failed;
	switch (row.state)
	{
	case Presentation::TorrentUiState::Downloading: return TorrentState::Downloading;
	case Presentation::TorrentUiState::Seeding: return TorrentState::Seeding;
	case Presentation::TorrentUiState::Completed: return TorrentState::Completed;
	case Presentation::TorrentUiState::Paused: return TorrentState::Paused;
	case Presentation::TorrentUiState::Queued: return TorrentState::Queued;
	case Presentation::TorrentUiState::Other: break;
	}
	return TorrentState::Checking;
}

TorrentRow SlintModelAdapter::toSlintRow(const Presentation::TorrentRowDto &row)
{
	// An idle torrent shows no rate, so that the active ones stand out.
	const auto rate = [](std::int64_t bytes, const std::string &label)
	{
		return bytes > 0 ? SlintUi::toSharedString(label) : slint::SharedString();
	};
	TorrentRow result{};
	result.id = SlintUi::toSharedTorrentId(row.id);
	result.name = SlintUi::toSharedString(row.name);
	result.state = toState(row);
	result.state_label = SlintUi::toSharedString(row.statusText);
	result.progress = row.progress;
	result.progress_label = SlintUi::toSharedString(row.progressLabel);
	result.size_label = SlintUi::toSharedString(row.sizeLabel);
	result.download_rate_label = rate(row.downloadRateBytes, row.downloadRateLabel);
	result.upload_rate_label = rate(row.uploadRateBytes, row.uploadRateLabel);
	result.eta_label = SlintUi::toSharedString(row.etaLabel);
	result.ratio_label = SlintUi::toSharedString(row.ratioLabel);
	result.seeds_label = SlintUi::toSharedString(row.seedsLabel);
	result.peers_label = SlintUi::toSharedString(row.peersLabel);
	result.paused = row.paused;
	result.selected = row.selected;
	return result;
}

void SlintModelAdapter::update(const std::vector<Presentation::TorrentRowDto> &rows)
{
	std::vector<TorrentRow> next;
	next.reserve(rows.size());
	for (const auto &row : rows)
		next.push_back(toSlintRow(row));
	lastUpdateStats_ = SlintUi::syncModel(*model_, next);
}
