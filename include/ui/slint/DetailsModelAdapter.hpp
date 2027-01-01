#pragma once

#include "main-window.h"
#include "presentation/UiDtos.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class DetailsModelAdapter
{
public:
	DetailsModelAdapter();

	void updateFiles(const std::vector<Presentation::TorrentFileRowDto> &rows);
	void updatePeers(const std::vector<Presentation::TorrentPeerRowDto> &rows);
	void updateTrackers(const std::vector<Presentation::TorrentTrackerRowDto> &rows);
	void updateOverview(const Presentation::TorrentOverviewDto &overview);
	void clear();

	const std::shared_ptr<slint::VectorModel<DetailFileRow>> &filesModel() const { return files_; }
	const std::shared_ptr<slint::VectorModel<DetailPeerRow>> &peersModel() const { return peers_; }
	const std::shared_ptr<slint::VectorModel<DetailTrackerRow>> &trackersModel() const { return trackers_; }
	const std::shared_ptr<slint::VectorModel<FactRow>> &transferFactsModel() const { return transferFacts_; }
	const std::shared_ptr<slint::VectorModel<FactRow>> &torrentFactsModel() const { return torrentFacts_; }
	// One pixel per range of pieces, as opaque as the range is complete. The view
	// stretches it and gives it its color.
	const slint::Image &pieceMap() const { return pieceMap_; }

private:
	std::shared_ptr<slint::VectorModel<DetailFileRow>> files_;
	std::shared_ptr<slint::VectorModel<DetailPeerRow>> peers_;
	std::shared_ptr<slint::VectorModel<DetailTrackerRow>> trackers_;
	std::shared_ptr<slint::VectorModel<FactRow>> transferFacts_;
	std::shared_ptr<slint::VectorModel<FactRow>> torrentFacts_;
	std::vector<std::uint8_t> pieces_;
	slint::Image pieceMap_;
};
