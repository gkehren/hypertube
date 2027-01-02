#include "sample_data.hpp"

#include "presentation/TrafficHistory.hpp"

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{
using slint::SharedString;

template <typename Row>
std::shared_ptr<slint::VectorModel<Row>> model(std::vector<Row> rows)
{
	return std::make_shared<slint::VectorModel<Row>>(std::move(rows));
}

TorrentRow torrent(int index, const char *name, TorrentState state, const char *stateLabel, float progress,
	const char *progressLabel, const char *size, const char *down, const char *up, const char *eta, const char *ratio,
	const char *seeds, const char *peers)
{
	TorrentRow row{};
	row.id = SharedString("sample-" + std::to_string(index));
	row.name = name;
	row.state = state;
	row.state_label = stateLabel;
	row.progress = progress;
	row.progress_label = progressLabel;
	row.size_label = size;
	row.download_rate_label = down;
	row.upload_rate_label = up;
	row.eta_label = eta;
	row.ratio_label = ratio;
	row.seeds_label = seeds;
	row.peers_label = peers;
	row.paused = state == TorrentState::Paused;
	return row;
}

std::vector<TorrentRow> torrents()
{
	using State = TorrentState;
	std::vector<TorrentRow> rows{
		torrent(1, "debian-13.2.0-amd64-DVD-1.iso", State::Downloading, "Downloading", 0.62f, "62%", "3.7 GB", "8.4 MB/s", "512 KB/s", "2 min 55 s", "0.08", "42 (318)", "7 (24)"),
		torrent(2, "Sintel.2010.4K.Blender.Foundation", State::Downloading, "Downloading", 0.17f, "17%", "11.2 GB", "3.1 MB/s", "96 KB/s", "51 min", "0.02", "18 (64)", "3 (11)"),
		torrent(3, "ubuntu-26.04-desktop-amd64.iso", State::Seeding, "Seeding", 1.0f, "100%", "5.9 GB", "", "1.8 MB/s", "", "2.41", "0 (1204)", "14 (96)"),
		torrent(4, "Internet Archive – Prelinger home movies, complete collection of the nineteen fifties", State::Queued, "Queued", 0.0f, "0%", "184 GB", "", "", "", "0.00", "0 (9)", "0 (2)"),
		torrent(5, "archlinux-2026.12.01-x86_64.iso", State::Paused, "Paused", 0.45f, "45%", "1.3 GB", "", "", "", "0.31", "0 (0)", "0 (0)"),
		torrent(6, "LibriVox audiobooks – Jules Verne", State::Completed, "Completed", 1.0f, "100%", "2.2 GB", "", "", "", "1.00", "0 (21)", "0 (3)"),
		torrent(7, "Big Buck Bunny", State::Failed, "No space left on device", 0.81f, "81%", "885 MB", "", "", "", "0.64", "0 (0)", "0 (0)"),
		torrent(8, "wikipedia_en_all_maxi_2026-10.zim", State::Checking, "Checking the files", 0.34f, "34%", "109 GB", "", "", "", "0.12", "0 (37)", "0 (5)"),
	};
	rows.front().selected = true;
	return rows;
}

void fillShell(const MainWindow &window)
{
	const auto &shell = window.global<AppState>();
	shell.set_version("0.1.0");

	Presentation::TrafficHistory history;
	for (int second = 0; second < 60; ++second)
	{
		const double wave = std::sin(second * 0.35) + 0.5 * std::sin(second * 0.9 + 1.0);
		history.add(static_cast<std::int64_t>((8.2 + 1.8 * wave) * 1024 * 1024),
			static_cast<std::int64_t>((2.1 + 0.5 * std::cos(second * 0.5)) * 1024 * 1024));
	}
	const auto &transfer = window.global<TransferStore>();
	transfer.set_download_rate("11.5 MB/s");
	transfer.set_upload_rate("2.4 MB/s");
	transfer.set_download_curve(SharedString(history.downloadCurve(transfer.get_graph_width(), transfer.get_graph_height())));
	transfer.set_upload_curve(SharedString(history.uploadCurve(transfer.get_graph_width(), transfer.get_graph_height())));
	transfer.set_curve_peak("11.8 MB/s");
	transfer.set_online(true);
	transfer.set_reachable(true);
	transfer.set_connection_label("Connected");
	transfer.set_dht_label("DHT: 312 nodes");
	transfer.set_free_space("214 GB free");
	transfer.set_limit_label("Evening: ↓ 12 MB/s  ↑ 2 MB/s");
	transfer.set_profiles(model<SharedString>({"Evening", "Work hours"}));
}

void fillTorrents(const MainWindow &window)
{
	const auto &store = window.global<TorrentStore>();
	const auto rows = torrents();
	store.set_total(static_cast<int>(rows.size()));
	store.set_selected_id(rows.front().id);
	store.set_selected_count(1);
	store.set_rows(model(rows));
	store.set_categories(model<CategoryRow>({
		{TorrentCategory::All, "All torrents", 8}, {TorrentCategory::Downloading, "Downloading", 2},
		{TorrentCategory::Seeding, "Seeding", 1}, {TorrentCategory::Completed, "Completed", 2},
		{TorrentCategory::Paused, "Paused", 1}, {TorrentCategory::Active, "Active", 3},
		{TorrentCategory::Inactive, "Inactive", 5}, {TorrentCategory::Failed, "With errors", 1},
	}));
}

void fillDetails(const MainWindow &window)
{
	const auto &store = window.global<DetailsStore>();
	TorrentSummary summary{};
	summary.id = "sample-1";
	summary.name = "debian-13.2.0-amd64-DVD-1.iso";
	summary.state = TorrentState::Downloading;
	summary.state_label = "Downloading";
	summary.progress = 0.62f;
	summary.progress_label = "62%";
	summary.save_path = "/Users/sample/Downloads";
	summary.pieces_label = "9 412 of 15 180 pieces, 256 KB each";
	store.set_summary(summary);
	store.set_state(LoadState::Ready);

	constexpr std::uint32_t ranges = 400;
	slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(ranges, 1);
	for (std::uint32_t index = 0; index < ranges; ++index)
	{
		const bool complete = index < 150 || (index * 37 % 100) < 42;
		const auto share = static_cast<std::uint8_t>(complete ? 255 : index * 53 % 90);
		pixels.begin()[index] = slint::Rgba8Pixel{255, 255, 255, share};
	}
	store.set_piece_map(slint::Image(pixels));
	store.set_transfer_facts(model<FactRow>({
		{"Downloaded", "2.3 GB", false}, {"Uploaded", "188 MB", false}, {"Share ratio", "0.08", false},
		{"Remaining", "2 min 55 s", false}, {"Active for", "9 min", false}, {"Wasted", "1.2 MB", false},
	}));
	store.set_torrent_facts(model<FactRow>({
		{"Size", "3.7 GB", false}, {"Added", "2026-12-30 21:04", false},
		{"Hash", "6a9759bffd5c0af65319979fb7832189f4f3c35d", true},
		{"Folder", "/Users/sample/Downloads", true}, {"Comment", "Debian DVD from cdimage.debian.org", false},
	}));

	const auto file = [](int index, const char *name, const char *folder, const char *size, float progress,
		const char *label, int priority, bool previewable) {
		DetailFileRow row;
		row.index = index;
		row.name = name;
		row.folder = folder;
		row.size_label = size;
		row.progress = progress;
		row.progress_label = label;
		row.priority = priority;
		row.previewable = previewable;
		return row;
	};
	store.set_files(model<DetailFileRow>({
		file(0, "Sintel.2010.4K.mkv", "Sintel", "9.8 GB", 0.19f, "19%", 7, true),
		file(1, "Sintel.2010.1080p.mp4", "Sintel", "1.2 GB", 0.04f, "4%", 4, true),
		file(2, "English.srt", "Sintel/Subtitles", "18 KB", 1.0f, "100%", 4, false),
		file(3, "Français.srt", "Sintel/Subtitles", "19 KB", 1.0f, "100%", 4, false),
		file(4, "poster.jpg", "Sintel", "2.1 MB", 0.0f, "0%", 0, false),
		file(5, "Readme.txt", "Sintel", "2 KB", 1.0f, "100%", 1, false),
	}));

	const auto peer = [](const char *address, const char *client, const char *progress, const char *down,
		const char *up, const char *flags) {
		DetailPeerRow row;
		row.address = address;
		row.client = client;
		row.progress_label = progress;
		row.download_speed_label = down;
		row.upload_speed_label = up;
		row.flags = flags;
		return row;
	};
	store.set_peers(model<DetailPeerRow>({
		peer("203.0.113.24:51413", "Transmission 4.0.6", "100%", "3.2 MB/s", "", "DEe"),
		peer("198.51.100.7:6881", "qBittorrent 5.1.0", "100%", "2.9 MB/s", "", "DEP"),
		peer("[2001:db8::42]:6889", "libtorrent 2.1.3", "71%", "1.1 MB/s", "384 KB/s", "DUEPe"),
		peer("192.0.2.180:49160", "Deluge 2.2.0", "38%", "", "128 KB/s", "UE"),
	}));

	const auto tracker = [](const char *url, TrackerState state, const char *label, const char *seeds,
		const char *peers, const char *next) {
		DetailTrackerRow row;
		row.url = url;
		row.state = state;
		row.status_label = label;
		row.seeds_label = seeds;
		row.peers_label = peers;
		row.next_announce_label = next;
		return row;
	};
	store.set_trackers(model<DetailTrackerRow>({
		tracker("http://bttracker.debian.org:6969/announce", TrackerState::Working, "Working", "318", "24", "24 min"),
		tracker("udp://tracker.example.org:1337/announce", TrackerState::Failed, "Connection timed out", "–", "–", "3 min"),
		tracker("https://tracker.example.net/announce", TrackerState::NotContacted, "Not contacted yet", "–", "–", "–"),
	}));
	store.set_download_limit("0");
	store.set_upload_limit("512 KB/s");
}

void fillSearch(const MainWindow &window)
{
	const auto result = [](const char *id, const char *name, const char *size, const char *seeders,
		const char *leechers, const char *published, bool favorite, bool added) {
		SearchResultRow row;
		row.id = id;
		row.name = name;
		row.size_label = size;
		row.seeders_label = seeders;
		row.leechers_label = leechers;
		row.published_label = published;
		row.favorite = favorite;
		row.added = added;
		row.magnet_available = true;
		return row;
	};
	const auto &store = window.global<SearchStore>();
	store.set_query("debian");
	store.set_provider("Torrents-CSV");
	store.set_idle(false);
	store.set_can_load_more(true);
	store.set_sort(SearchSort::Seeders);
	store.set_recent(model<SharedString>({"debian", "blender open movie", "librivox"}));
	store.set_results(model<SearchResultRow>({
		result("a", "debian-13.2.0-amd64-DVD-1.iso", "3.7 GB", "318", "24", "2026-11-15", false, true),
		result("b", "debian-13.2.0-amd64-netinst.iso", "784 MB", "1204", "31", "2026-11-15", true, false),
		result("c", "debian-live-13.2.0-amd64-gnome.iso", "3.4 GB", "96", "8", "2026-11-15", false, false),
		result("d", "debian-13.2.0-arm64-netinst.iso", "702 MB", "41", "2", "2026-11-15", false, false),
		result("e", "debian-edu-13.2.0-amd64-netinst.iso, with the complete documentation of the distribution", "1.1 GB", "7", "0", "–", false, false),
	}));
	store.set_favorites(model<SearchResultRow>({
		result("b", "debian-13.2.0-amd64-netinst.iso", "784 MB", "1204", "31", "2026-11-15", true, false),
		result("f", "Sintel.2010.4K.Blender.Foundation", "11.2 GB", "64", "11", "2010-09-30", true, true),
	}));
}

void fillLogs(const MainWindow &window)
{
	window.global<LogStore>().set_rows(model<LogRow>({
		{"21:02:11.204", "Info", "app", "Hypertube started", 1},
		{"21:02:11.318", "Info", "torrent", "Listening on port 6881", 1},
		{"21:02:14.560", "Warning", "torrent", "No port mapping: the router did not answer", 2},
		{"21:04:02.087", "Info", "torrent", "Added debian-13.2.0-amd64-DVD-1.iso", 1},
		{"21:05:37.442", "Info", "search", "Search finished with 5 results", 1},
		{"21:07:40.915", "Error", "torrent", "Big Buck Bunny: No space left on device", 3},
	}));
}

void fillPreferences(const MainWindow &window)
{
	const auto &store = window.global<PreferencesStore>();
	store.set_download_path("/Users/sample/Downloads");
	store.set_max_downloads("3");
	store.set_max_seeds("5");
	store.set_seed_ratio("2.0");
	store.set_download_limit("0");
	store.set_upload_limit("2 MB/s");
	store.set_schedule_enabled(true);
	store.set_profile_names(model<SharedString>({"Evening", "Work hours"}));
	store.set_profiles(model<ProfileRow>({
		{"profile-1", "Evening", "12 MB/s", "2 MB/s"}, {"profile-2", "Work hours", "1 MB/s", "256 KB/s"}}));
	RuleRow rule;
	rule.monday = rule.tuesday = rule.wednesday = rule.thursday = rule.friday = true;
	rule.start = "09:00";
	rule.end = "18:00";
	rule.profile = 1;
	rule.enabled = true;
	store.set_rules(model<RuleRow>({rule}));
	store.set_listen_port("6881");
	store.set_max_connections("200");
	store.set_proxy_types(model<SharedString>({"SOCKS5", "HTTP"}));
	store.set_proxy_enabled(true);
	store.set_proxy_host("proxy.example.org");
	store.set_proxy_port("1080");
	store.set_proxy_password_stored(true);
	WatchedFolderRow folder;
	folder.path = "/Users/sample/Torrents";
	folder.action = 1;
	folder.archive_path = "Added";
	folder.enabled = true;
	store.set_folders(model<WatchedFolderRow>({folder}));
	store.set_torznab_enabled(true);
	store.set_torznab_url("http://127.0.0.1:9117/api/v2.0/indexers/all/results/torznab");
	store.set_torznab_key_stored(true);
}
} // namespace

namespace SampleData
{
void fill(const MainWindow &window)
{
	fillShell(window);
	fillTorrents(window);
	fillDetails(window);
	fillSearch(window);
	fillLogs(window);
	fillPreferences(window);
}

void fillManyTorrents(const MainWindow &window, int count)
{
	const auto templates = torrents();
	std::vector<TorrentRow> rows;
	rows.reserve(static_cast<std::size_t>(count));
	for (int index = 0; index < count; ++index)
	{
		auto row = templates[static_cast<std::size_t>(index) % templates.size()];
		row.id = SharedString("sample-" + std::to_string(index));
		row.selected = index == 0;
		rows.push_back(std::move(row));
	}
	window.global<TorrentStore>().set_rows(model(std::move(rows)));
	window.global<TorrentStore>().set_total(count);
}

void clearTorrents(const MainWindow &window)
{
	const auto &store = window.global<TorrentStore>();
	store.set_rows(model<TorrentRow>({}));
	store.set_total(0);
	store.set_selected_count(0);
	store.set_selected_id("");
	const auto &details = window.global<DetailsStore>();
	details.set_summary({});
	details.set_state(LoadState::Empty);
	details.set_message("Select a torrent to see its details");
}
} // namespace SampleData
