#include "MainWindowFactory.hpp"
#include "sample_data.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace
{
struct View
{
	std::string name;
	// Runs after the sample data is in place.
	std::function<void(const MainWindow &)> prepare;
};

void showToast(const MainWindow &window, NoticeLevel level, const char *title, const char *message, const char *action)
{
	const auto &toast = window.global<ToastStore>();
	toast.set_level(level);
	toast.set_title(title);
	toast.set_message(message);
	toast.set_action(action);
	toast.set_visible(true);
}

std::vector<View> makeViews()
{
	const auto tab = [](AppTab value) {
		return [value](const MainWindow &window) { window.global<AppState>().set_active_tab(value); };
	};
	const auto details = [](DetailsTab value) {
		return [value](const MainWindow &window) { window.global<DetailsStore>().set_tab(value); };
	};
	const auto preferences = [](PreferencesSection value) {
		return [value](const MainWindow &window) {
			window.global<AppState>().set_active_tab(AppTab::Preferences);
			window.global<PreferencesStore>().set_section(value);
		};
	};
	const auto dialog = [](DialogKind value) {
		return [value](const MainWindow &window) {
			const auto &store = window.global<DialogStore>();
			store.set_subject("debian-13.2.0-amd64-DVD-1.iso");
			store.set_subject_count(1);
			store.set_directory("/Users/sample/Downloads");
			store.set_open(value);
		};
	};
	const auto search = [](bool searching, bool failed, const char *message) {
		return [=](const MainWindow &window) {
			window.global<AppState>().set_active_tab(AppTab::Search);
			const auto &store = window.global<SearchStore>();
			store.set_results(std::make_shared<slint::VectorModel<SearchResultRow>>());
			store.set_idle(!searching && !failed && message[0] == '\0');
			store.set_searching(searching);
			store.set_failed(failed);
			store.set_message(message);
			store.set_can_load_more(false);
		};
	};

	return {
		{"torrents", [](const MainWindow &) {}},
		{"torrents-empty", SampleData::clearTorrents},
		{"torrents-filtered", [](const MainWindow &window) {
			const auto &store = window.global<TorrentStore>();
			store.set_rows(std::make_shared<slint::VectorModel<TorrentRow>>());
			store.set_filter("fedora");
		}},
		{"torrents-10000", [](const MainWindow &window) { SampleData::fillManyTorrents(window, 10000); }},
		{"torrents-compact", [](const MainWindow &window) {
			window.global<AppState>().set_sidebar_collapsed(true);
			window.global<AppState>().set_details_collapsed(true);
		}},
		{"details-files", details(DetailsTab::Files)},
		{"details-peers", details(DetailsTab::Peers)},
		{"details-trackers", details(DetailsTab::Trackers)},
		{"details-options", details(DetailsTab::Settings)},
		{"search", tab(AppTab::Search)},
		{"search-start", search(false, false, "")},
		{"search-running", search(true, false, "")},
		{"search-empty", search(false, false, "No torrent found")},
		{"search-failed", search(false, true, "The search service did not answer. Try again in a moment.")},
		{"saved", tab(AppTab::Favorites)},
		{"saved-empty", [](const MainWindow &window) {
			window.global<AppState>().set_active_tab(AppTab::Favorites);
			window.global<SearchStore>().set_favorites(std::make_shared<slint::VectorModel<SearchResultRow>>());
		}},
		{"log", tab(AppTab::Logs)},
		{"log-empty", [](const MainWindow &window) {
			window.global<AppState>().set_active_tab(AppTab::Logs);
			window.global<LogStore>().set_rows(std::make_shared<slint::VectorModel<LogRow>>());
		}},
		{"preferences-general", preferences(PreferencesSection::General)},
		{"preferences-speed", preferences(PreferencesSection::Speed)},
		{"preferences-connection", preferences(PreferencesSection::Connection)},
		{"preferences-automation", preferences(PreferencesSection::Automation)},
		{"preferences-search", preferences(PreferencesSection::Search)},
		{"preferences-appearance", preferences(PreferencesSection::Appearance)},
		{"preferences-errors", [](const MainWindow &window) {
			window.global<AppState>().set_active_tab(AppTab::Preferences);
			const auto &store = window.global<PreferencesStore>();
			store.set_max_downloads("many");
			store.set_max_downloads_error("This must be a whole number between 1 and 1000");
			store.set_dirty(true);
			store.set_message_level(NoticeLevel::Error);
			store.set_message("Correct the fields in red first.");
		}},
		{"dialog-add", [dialog](const MainWindow &window) {
			dialog(DialogKind::AddTorrent)(window);
			window.global<DialogStore>().set_source("/Users/sample/Downloads/debian-13.2.0-amd64-DVD-1.iso.torrent");
			window.global<DialogStore>().set_summary("debian-13.2.0-amd64-DVD-1.iso – 3.7 GB, 1 file");
		}},
		{"dialog-remove", dialog(DialogKind::RemoveTorrents)},
		{"dialog-move", dialog(DialogKind::MoveData)},
		{"dialog-tracker", dialog(DialogKind::AddTracker)},
		{"dialog-shortcuts", dialog(DialogKind::Shortcuts)},
		{"dialog-about", dialog(DialogKind::About)},
		{"toast-success", [](const MainWindow &window) {
			showToast(window, NoticeLevel::Success, "Download finished", "debian-13.2.0-amd64-DVD-1.iso", "Open folder");
		}},
		{"toast-error", [](const MainWindow &window) {
			showToast(window, NoticeLevel::Error, "The data was not moved",
				"Big Buck Bunny: the destination already contains a file with the same name.", "");
		}},
	};
}

void writeU16(std::ofstream &output, std::uint16_t value)
{
	output.put(static_cast<char>(value & 0xff));
	output.put(static_cast<char>((value >> 8) & 0xff));
}

void writeU32(std::ofstream &output, std::uint32_t value)
{
	for (unsigned shift = 0; shift < 32; shift += 8)
		output.put(static_cast<char>((value >> shift) & 0xff));
}

bool writeBmp(const std::filesystem::path &path, const slint::SharedPixelBuffer<slint::Rgba8Pixel> &pixels)
{
	std::ofstream output(path, std::ios::binary);
	if (!output)
		return false;
	const std::uint32_t rowSize = (pixels.width() * 3u + 3u) & ~3u;
	const std::uint32_t pixelBytes = rowSize * pixels.height();
	output.put('B'); output.put('M');
	writeU32(output, 54u + pixelBytes);
	writeU32(output, 0); writeU32(output, 54);
	writeU32(output, 40); writeU32(output, pixels.width()); writeU32(output, pixels.height());
	writeU16(output, 1); writeU16(output, 24); writeU32(output, 0); writeU32(output, pixelBytes);
	writeU32(output, 2835); writeU32(output, 2835); writeU32(output, 0); writeU32(output, 0);
	const std::array<char, 3> padding {};
	for (std::uint32_t y = pixels.height(); y-- > 0;)
	{
		const auto *row = pixels.begin() + y * pixels.width();
		for (std::uint32_t x = 0; x < pixels.width(); ++x)
		{
			output.put(static_cast<char>(row[x].b));
			output.put(static_cast<char>(row[x].g));
			output.put(static_cast<char>(row[x].r));
		}
		output.write(padding.data(), rowSize - pixels.width() * 3u);
	}
	return output.good();
}
} // namespace

// Usage: slint-visual-snapshots [directory] [view] [size] [theme]
// An empty filter matches everything.
int main(int argc, char **argv)
{
	const auto argument = [&](int index) { return argc > index ? std::string(argv[index]) : std::string(); };
	const std::filesystem::path outputDirectory = argc > 1 ? argv[1] : "slint-snapshots";
	const std::string requestedView = argument(2);
	const std::string requestedSize = argument(3);
	const std::string requestedTheme = argument(4);
	std::error_code error;
	std::filesystem::create_directories(outputDirectory, error);
	if (error)
	{
		std::cerr << "Cannot create snapshot directory: " << error.message() << '\n';
		return 1;
	}

	const std::vector<std::pair<std::string, Theme>> themes {
		{ "dark", Theme::Dark }, { "ocean", Theme::Ocean }, { "nord", Theme::Nord },
		{ "dracula", Theme::Dracula }, { "cyberpunk", Theme::Cyberpunk },
		{ "system", Theme::System }, { "light", Theme::Light }, { "high-contrast", Theme::HighContrast }
	};
	const std::string referenceSize = "1280x760";
	const std::vector<std::pair<unsigned, unsigned>> sizes {
		{ 760, 560 }, { 900, 700 }, { 1024, 768 }, { 1280, 760 }, { 1440, 900 }, { 1920, 1080 }
	};

	std::size_t generated = 0;
	for (const auto &[width, height] : sizes)
	{
		const std::string sizeName = std::to_string(width) + "x" + std::to_string(height);
		if (!requestedSize.empty() && requestedSize != sizeName)
			continue;
		for (const auto &[themeName, theme] : themes)
		{
			if (!requestedTheme.empty() && requestedTheme != themeName)
				continue;
			// The layout does not depend on the theme, so each one is captured at
			// one size only, unless a size is requested.
			if (requestedSize.empty() && requestedTheme.empty() && sizeName != referenceSize && theme != Theme::Dark)
				continue;
			for (const auto &view : makeViews())
			{
				if (!requestedView.empty() && requestedView != view.name)
					continue;
				auto window = SlintUi::createMainWindow();
				window->global<Tokens>().set_theme(theme);
				window->window().set_size(slint::PhysicalSize { slint::Size<uint32_t> { width, height } });
				SampleData::fill(*window);
				view.prepare(*window);
				window->show();
				const auto pixels = window->window().take_snapshot();
				window->hide();
				const auto filename = view.name + '-' + themeName + '-' + sizeName + ".bmp";
				if (!pixels)
				{
					std::cerr << "Renderer could not capture " << filename << '\n';
					return 1;
				}
				if (!writeBmp(outputDirectory / filename, *pixels))
				{
					std::cerr << "Cannot write " << filename << '\n';
					return 1;
				}
				++generated;
			}
		}
	}
	if (generated == 0)
	{
		std::cerr << "No snapshot matched the requested filters\n";
		return 1;
	}
	std::cout << "Generated " << generated << " Slint snapshots in " << outputDirectory << '\n';
	return 0;
}
