#pragma once

#include "Logger.hpp"
#include "TorrentManager.hpp"
#include "presentation/UiDtos.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace Presentation
{
class LogsPresenter
{
public:
	explicit LogsPresenter(TorrentManager &torrentManager);

	// Logs the new events of the torrents and returns them.
	std::vector<TorrentEvent> update();
	void clear();
	// Keeps the entries whose message or category contains the text, ignoring case.
	void setTextFilter(std::string filter);
	void setMaxEntries(std::size_t maxEntries) { maxEntries_ = maxEntries; }
	std::size_t maxEntries() const { return maxEntries_; }
	void setLevelEnabled(Utils::LogLevel level, bool enabled);
	bool levelEnabled(Utils::LogLevel level) const;
	std::vector<LogRowDto> buildRows() const;

private:
	TorrentManager &torrentManager;
	std::size_t maxEntries_ = 1000;
	std::string textFilter_;
	bool showDebug_ = false;
	bool showInfo_ = true;
	bool showWarnings_ = true;
	bool showErrors_ = true;

	void addLogEntry(const std::string &category, const std::string &message, Utils::LogLevel level);
};
} // namespace Presentation
