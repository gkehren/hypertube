#include "TransferController.hpp"

#include "ModelSync.hpp"
#include "SlintString.hpp"
#include "presentation/UiFormatters.hpp"
#include "utils/AppPaths.hpp"

#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

using Presentation::NotificationSeverity;
namespace Format = Presentation::UiFormatters;

namespace
{
std::string describeLimits(int download, int upload)
{
	if (download == 0 && upload == 0)
		return "No speed limit";
	const auto side = [](const char *arrow, int limit)
	{
		return std::string(arrow) + (limit == 0 ? "no limit" : Format::formatSpeedLimit(limit));
	};
	return side("↓ ", download) + "  " + side("↑ ", upload);
}

std::string localTime(std::chrono::system_clock::time_point time)
{
	std::tm local{};
	if (!Utils::SystemUtils::getLocalTime(std::chrono::system_clock::to_time_t(time), local))
		return {};
	return Format::formatTimeOfDay(local.tm_hour * 60 + local.tm_min);
}
} // namespace

namespace SlintUi
{
TransferController::TransferController(App &app, MainWindow &window, AliveFlag alive,
	std::function<std::string()> downloadDirectory, Notify notify)
	: app_(app), window_(window), alive_(std::move(alive)), downloadDirectory_(std::move(downloadDirectory)),
	  notify_(std::move(notify)), profiles_(std::make_shared<slint::VectorModel<slint::SharedString>>())
{
	window_.global<TransferStore>().set_profiles(profiles_);
}

void TransferController::tick()
{
	app_.bandwidth().tick();
	const auto now = std::chrono::steady_clock::now();
	if (lastSample_ != std::chrono::steady_clock::time_point{} && now - lastSample_ < std::chrono::seconds(1))
		return;
	lastSample_ = now;
	refreshTraffic();
	refreshConnection();
	refreshLimits();
	refreshFreeSpace(now);
	reportWatchedFolders();
}

void TransferController::refreshTraffic()
{
	std::int64_t download = 0;
	std::int64_t upload = 0;
	if (const auto statuses = app_.torrentManager().getStatusCache())
	{
		for (const auto &[hash, status] : *statuses)
		{
			download += status.download_payload_rate;
			upload += status.upload_payload_rate;
		}
	}
	history_.add(download, upload);

	const auto &store = window_.global<TransferStore>();
	store.set_download_rate(toSharedString(Format::formatRate(download)));
	store.set_upload_rate(toSharedString(Format::formatRate(upload)));
	// The curves are only drawn next to the names of the sections.
	if (window_.global<AppState>().get_sidebar_collapsed())
		return;
	const float width = store.get_graph_width();
	const float height = store.get_graph_height();
	store.set_download_curve(toSharedString(history_.downloadCurve(width, height)));
	store.set_upload_curve(toSharedString(history_.uploadCurve(width, height)));
	const auto peak = history_.peak();
	store.set_curve_peak(peak > 0 ? toSharedString(Format::formatRate(peak)) : slint::SharedString());
}

void TransferController::refreshConnection()
{
	const auto stats = app_.torrentManager().getSessionStats();
	const bool active = app_.torrentManager().isNetworkActive();
	const char *label = "Connecting";
	const char *hint = "Opening the listening port.";
	if (!active)
	{
		label = "Offline";
		hint = "The network is stopped. The log explains why.";
	}
	else if (stats.hasIncomingConnections)
	{
		label = "Connected";
		hint = "Other people can reach you.";
	}
	else if (stats.listening)
	{
		label = "Online";
		hint = "Nobody has reached you yet. If this lasts, open the listening port on your router.";
	}
	const auto &store = window_.global<TransferStore>();
	store.set_online(active && stats.listening);
	store.set_reachable(active && stats.hasIncomingConnections);
	store.set_connection_label(slint::SharedString(label));
	store.set_connection_hint(slint::SharedString(hint));
	store.set_dht_label(stats.dhtNodes > 0 ? toSharedString("DHT: " + std::to_string(stats.dhtNodes) + " nodes")
		: slint::SharedString());
}

void TransferController::refreshLimits()
{
	std::vector<slint::SharedString> names;
	for (const auto &profile : app_.settingsConfigManager().getPreferencesSettings().bandwidth.profiles)
		names.push_back(toSharedString(profile.name));
	syncModel(*profiles_, names);

	const auto effective = app_.bandwidth().effective();
	const std::string limits = describeLimits(effective.downloadLimit, effective.uploadLimit);
	const bool overridden = effective.source == EffectiveBandwidth::Source::Override;
	const bool baseline = effective.source == EffectiveBandwidth::Source::Baseline;
	std::string hint = baseline ? "Normal limits" : overridden ? "Chosen for a while" : "Chosen by the schedule";
	if (effective.until)
		hint += " until " + localTime(*effective.until);
	hint += ". Click to change the limits for a while.";
	const auto &store = window_.global<TransferStore>();
	store.set_overridden(overridden);
	store.set_limit_label(toSharedString(baseline || effective.profileId.empty() ? limits
		: effective.profileName + ": " + limits));
	store.set_limit_hint(toSharedString(hint));
}

void TransferController::refreshFreeSpace(std::chrono::steady_clock::time_point now)
{
	if (checkingSpace_ || (lastSpaceCheck_ != std::chrono::steady_clock::time_point{}
		&& now - lastSpaceCheck_ < std::chrono::seconds(10)))
		return;
	lastSpaceCheck_ = now;
	checkingSpace_ = true;
	// A network drive can take a long time to answer.
	runInBackground(alive_, [path = Utils::AppPaths::expandUserPath(downloadDirectory_())]() -> std::optional<std::uintmax_t> {
		std::error_code error;
		auto directory = path;
		// The folder may not exist before the first download.
		while (!std::filesystem::exists(directory, error) && directory.has_parent_path()
			&& directory != directory.parent_path())
			directory = directory.parent_path();
		const auto space = std::filesystem::space(directory, error);
		return error ? std::nullopt : std::optional(space.available);
	}, [this](std::optional<std::uintmax_t> available) {
		checkingSpace_ = false;
		window_.global<TransferStore>().set_free_space(available
			? toSharedString(Format::formatBytes(static_cast<std::int64_t>(*available)) + " free") : slint::SharedString());
	});
}

void TransferController::reportWatchedFolders()
{
	std::size_t imported = 0;
	std::string lastImported;
	for (const auto &event : app_.watchedFolders().drainEvents())
	{
		// A file that stays in its folder is a duplicate at each start.
		if (event.kind == WatchedFolderEvent::Kind::Duplicate)
			continue;
		if (event.kind == WatchedFolderEvent::Kind::Failed)
		{
			notify_({NotificationSeverity::Warning, "Watched folder", event.message});
			continue;
		}
		++imported;
		lastImported = std::filesystem::path(event.path).filename().string();
	}
	if (imported > 0)
		notify_({NotificationSeverity::Success, "Added from a watched folder",
			imported == 1 ? lastImported : std::to_string(imported) + " torrents"});
}

void TransferController::overrideLimits(int profile, int minutes)
{
	std::string id;
	if (profile >= 0)
	{
		const auto profiles = app_.settingsConfigManager().getPreferencesSettings().bandwidth.profiles;
		if (static_cast<std::size_t>(profile) >= profiles.size())
			return;
		id = profiles[static_cast<std::size_t>(profile)].id;
	}
	const Result result = minutes > 0 ? app_.bandwidth().overrideFor(id, std::chrono::minutes(minutes))
		: app_.bandwidth().overrideUntilNextTransition(id);
	if (!result)
		notify_({NotificationSeverity::Warning, "The limits did not change", result.message});
	refreshLimits();
}

void TransferController::clearOverride()
{
	app_.bandwidth().clearOverride();
	refreshLimits();
}
} // namespace SlintUi
