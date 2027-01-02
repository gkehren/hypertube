#pragma once

#include "ModelSync.hpp"
#include "main-window.h"
#include "presentation/UiDtos.hpp"

#include <slint.h>

#include <memory>
#include <vector>

class SlintModelAdapter
{
public:
	using UpdateStats = SlintUi::ModelChanges;
	using Model = slint::VectorModel<TorrentRow>;

	SlintModelAdapter();

	std::shared_ptr<Model> model() const { return model_; }
	void update(const std::vector<Presentation::TorrentRowDto> &rows);
	UpdateStats lastUpdateStats() const { return lastUpdateStats_; }

	static TorrentState toState(const Presentation::TorrentRowDto &row);

private:
	static TorrentRow toSlintRow(const Presentation::TorrentRowDto &row);

	std::shared_ptr<Model> model_;
	UpdateStats lastUpdateStats_;
};
