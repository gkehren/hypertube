#pragma once

#include "LogModelAdapter.hpp"
#include "main-window.h"
#include "presentation/LogsPresenter.hpp"
#include "presentation/SearchPresenter.hpp"
#include "presentation/TorrentDetailsPresenter.hpp"
#include "presentation/TorrentListPresenter.hpp"
#include "presentation/UiNotifications.hpp"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace SlintUi
{
using Notify = std::function<void(Presentation::UiNotification)>;

// The list of torrents and the commands that apply to its selection.
class TorrentUiController
{
public:
	// changed() runs after the list or its selection changed. layoutChanged()
	// runs after a choice that must be remembered, such as the sort order.
	TorrentUiController(Presentation::TorrentListPresenter &presenter,
		Presentation::TorrentDetailsPresenter &detailsPresenter, MainWindow &window,
		std::function<void()> changed, std::function<void()> layoutChanged, Notify notify);

	void select(const std::string &id, bool toggle, bool range);
	void selectAll();
	void clearSelection();
	void moveSelection(int offset, bool extend);
	void setCategory(TorrentCategory category);
	void setTextFilter(const std::string &filter);
	void sortBy(TorrentSort field);
	// Restores a saved order without saving it again.
	void restoreSort(int field, bool ascending);

	void run(UiTorrentCommand command);
	void togglePaused(const std::string &id);
	void pauseAll();
	void resumeAll();
	void askRemove();
	void confirmRemove(RemovalMode mode);
	void askMove();
	void confirmMove();
	void copyMagnet();
	void openFolder();
	void openFolderOf(const std::string &id);

private:
	void notify(Presentation::NotificationSeverity severity, std::string title, std::string message = {});
	void runOn(const std::vector<std::string> &ids, ::TorrentCommand command);
	void reportFailures(const std::string &title, const Presentation::TorrentBatchResult &result);
	void showSort();
	// Names the torrents a dialog is about.
	void setDialogSubject(const std::vector<std::string> &ids);
	// Points the details presenter at the primary selection.
	bool usePrimarySelection();

	Presentation::TorrentListPresenter &presenter_;
	Presentation::TorrentDetailsPresenter &detailsPresenter_;
	MainWindow &window_;
	std::function<void()> changed_;
	std::function<void()> layoutChanged_;
	Notify notify_;
	// What the open dialog applies to, whatever happens to the selection.
	std::vector<std::string> dialogIds_;
	int revealRequest_ = 0;
};

class SearchUiController
{
public:
	SearchUiController(Presentation::SearchPresenter &presenter, MainWindow &window, std::function<void()> changed,
		Notify notify);

	void execute(const std::string &query);
	void cancel();
	void loadMore();
	void sortBy(SearchSort field);
	void toggleFavorite(const std::string &id);
	void removeFavorite(const std::string &id);
	void copyMagnet(const std::string &id);
	void clearHistory();
	// A result or a saved torrent. Valid until the next search or change.
	const TorrentSearchResult *find(const std::string &id) const;

private:
	Presentation::SearchPresenter &presenter_;
	MainWindow &window_;
	std::function<void()> changed_;
	Notify notify_;
};

class DetailsUiController
{
public:
	DetailsUiController(Presentation::TorrentDetailsPresenter &presenter, MainWindow &window,
		std::function<void()> changed, std::function<void()> layoutChanged, Notify notify);

	void selectTab(DetailsTab tab);
	void previewFile(int fileIndex);
	// Plays the largest media file, as soon as the list of files is known.
	void preview();
	void setFilePriority(int fileIndex, int priority);
	void setAllPriorities(int priority);
	void copyText(const std::string &text);
	void askTracker();
	void confirmTracker();
	void removeTracker(const std::string &url);
	void applyLimits(const std::string &downloadLimit, const std::string &uploadLimit);
	void setSequential(bool enabled);
	void poll();

private:
	void notify(Presentation::NotificationSeverity severity, std::string title, std::string message = {});
	// Shows a failure, and refreshes the details in any case.
	void finish(const Result &result, const char *failureTitle);

	Presentation::TorrentDetailsPresenter &presenter_;
	MainWindow &window_;
	std::function<void()> changed_;
	std::function<void()> layoutChanged_;
	Notify notify_;
	std::chrono::steady_clock::time_point previewDeadline_{};
};

class LogUiController
{
public:
	LogUiController(Presentation::LogsPresenter &presenter, LogModelAdapter &model, MainWindow &window, Notify notify);

	void setLevel(LogLevel level, bool enabled);
	void setTextFilter(const std::string &filter);
	void clear();
	void exportReport();
	void copy(const std::string &text);

private:
	void showLevels();
	Presentation::LogsPresenter &presenter_;
	LogModelAdapter &model_;
	MainWindow &window_;
	Notify notify_;
};
} // namespace SlintUi
