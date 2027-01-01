#pragma once

#include "BackgroundTask.hpp"
#include "SlintControllerFacades.hpp"
#include "app/App.hpp"
#include "main-window.h"
#include "presentation/TrafficHistory.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace SlintUi
{
// Session-wide state: traffic, connection, speed limits, free space and the
// torrents added by the watched folders.
class TransferController
{
public:
	TransferController(App &app, MainWindow &window, AliveFlag alive, std::function<std::string()> downloadDirectory,
		Notify notify);

	// Called several times a second. Most of the work runs once per second.
	void tick();
	// profile is the position in the saved list, or -1 for no limit. 0 minutes
	// lasts until the next change of the schedule.
	void overrideLimits(int profile, int minutes);
	void clearOverride();

private:
	void refreshTraffic();
	void refreshConnection();
	void refreshLimits();
	void refreshFreeSpace(std::chrono::steady_clock::time_point now);
	void reportWatchedFolders();

	App &app_;
	MainWindow &window_;
	AliveFlag alive_;
	std::function<std::string()> downloadDirectory_;
	Notify notify_;
	Presentation::TrafficHistory history_;
	std::shared_ptr<slint::VectorModel<slint::SharedString>> profiles_;
	std::chrono::steady_clock::time_point lastSample_{};
	std::chrono::steady_clock::time_point lastSpaceCheck_{};
	bool checkingSpace_ = false;
};
} // namespace SlintUi
