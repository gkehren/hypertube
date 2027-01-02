#include "DetailsModelAdapter.hpp"
#include "ModelSync.hpp"
#include "SlintString.hpp"

#include <algorithm>
#include <string>

namespace
{
std::string folderOf(const std::string &relativePath)
{
	const auto separator = relativePath.find_last_of("/\\");
	return separator == std::string::npos ? std::string() : relativePath.substr(0, separator);
}

TrackerState toState(Presentation::TrackerUiState state)
{
	switch (state)
	{
	case Presentation::TrackerUiState::Updating: return TrackerState::Updating;
	case Presentation::TrackerUiState::Working: return TrackerState::Working;
	case Presentation::TrackerUiState::Failed: return TrackerState::Failed;
	case Presentation::TrackerUiState::NotContacted: break;
	}
	return TrackerState::NotContacted;
}

std::vector<FactRow> toFacts(const std::vector<Presentation::FactDto> &facts)
{
	std::vector<FactRow> rows;
	rows.reserve(facts.size());
	for (const auto &fact : facts)
	{
		FactRow row{};
		row.label = SlintUi::toSharedString(fact.label);
		row.value = SlintUi::toSharedString(fact.value);
		row.copyable = fact.copyable;
		rows.push_back(std::move(row));
	}
	return rows;
}
} // namespace

DetailsModelAdapter::DetailsModelAdapter()
	: files_(std::make_shared<slint::VectorModel<DetailFileRow>>()),
	  peers_(std::make_shared<slint::VectorModel<DetailPeerRow>>()),
	  trackers_(std::make_shared<slint::VectorModel<DetailTrackerRow>>()),
	  transferFacts_(std::make_shared<slint::VectorModel<FactRow>>()),
	  torrentFacts_(std::make_shared<slint::VectorModel<FactRow>>())
{
}

void DetailsModelAdapter::updateFiles(const std::vector<Presentation::TorrentFileRowDto> &rows)
{
	std::vector<DetailFileRow> next;
	next.reserve(rows.size());
	for (const auto &row : rows)
	{
		DetailFileRow result{};
		result.index = row.index;
		result.name = SlintUi::toSharedString(row.name);
		result.folder = SlintUi::toSharedString(folderOf(row.relativePath));
		result.size_label = SlintUi::toSharedString(row.sizeLabel);
		result.progress = row.progress;
		result.progress_label = SlintUi::toSharedString(row.progressLabel);
		result.priority = row.priority;
		result.previewable = row.previewable;
		next.push_back(std::move(result));
	}
	SlintUi::syncModel(*files_, next);
}

void DetailsModelAdapter::updatePeers(const std::vector<Presentation::TorrentPeerRowDto> &rows)
{
	std::vector<DetailPeerRow> next;
	next.reserve(rows.size());
	for (const auto &row : rows)
	{
		DetailPeerRow result{};
		result.address = SlintUi::toSharedString(row.address);
		result.client = SlintUi::toSharedString(row.client);
		result.flags = SlintUi::toSharedString(row.flags);
		result.progress_label = SlintUi::toSharedString(row.progressLabel);
		result.download_speed_label = SlintUi::toSharedString(row.downloadSpeedLabel);
		result.upload_speed_label = SlintUi::toSharedString(row.uploadSpeedLabel);
		next.push_back(std::move(result));
	}
	SlintUi::syncModel(*peers_, next);
}

void DetailsModelAdapter::updateTrackers(const std::vector<Presentation::TorrentTrackerRowDto> &rows)
{
	std::vector<DetailTrackerRow> next;
	next.reserve(rows.size());
	for (const auto &row : rows)
	{
		DetailTrackerRow result{};
		result.url = SlintUi::toSharedString(row.url);
		result.state = toState(row.state);
		result.status_label = SlintUi::toSharedString(row.statusLabel);
		result.seeds_label = SlintUi::toSharedString(row.seedsLabel);
		result.peers_label = SlintUi::toSharedString(row.peersLabel);
		result.next_announce_label = SlintUi::toSharedString(row.nextAnnounceLabel);
		next.push_back(std::move(result));
	}
	SlintUi::syncModel(*trackers_, next);
}

void DetailsModelAdapter::updateOverview(const Presentation::TorrentOverviewDto &overview)
{
	SlintUi::syncModel(*transferFacts_, toFacts(overview.transfer));
	SlintUi::syncModel(*torrentFacts_, toFacts(overview.torrent));
	if (overview.pieceMap == pieces_)
		return;
	pieces_ = overview.pieceMap;
	if (pieces_.empty())
	{
		pieceMap_ = slint::Image();
		return;
	}
	slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(static_cast<std::uint32_t>(pieces_.size()), 1);
	std::transform(pieces_.begin(), pieces_.end(), pixels.begin(), [](std::uint8_t share) {
		return slint::Rgba8Pixel{255, 255, 255, share};
	});
	pieceMap_ = slint::Image(pixels);
}

void DetailsModelAdapter::clear()
{
	updateFiles({});
	updatePeers({});
	updateTrackers({});
	updateOverview({});
}
