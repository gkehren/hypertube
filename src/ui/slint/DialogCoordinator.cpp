#include "DialogCoordinator.hpp"

#include "SlintString.hpp"
#include "presentation/UiFormatters.hpp"
#include "utils/SingleInstance.hpp"

#include <libtorrent/magnet_uri.hpp>

#include <utility>

namespace
{
std::string trimmed(const std::string &value)
{
	const auto first = value.find_first_not_of(" \t\r\n");
	return first == std::string::npos ? std::string()
		: value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

std::string describeMagnet(const std::string &uri)
{
	lt::error_code error;
	const auto parameters = lt::parse_magnet_uri(uri, error);
	return error || parameters.name.empty() ? std::string() : parameters.name;
}
} // namespace

namespace SlintUi
{
NativePicker::NativePicker(std::shared_ptr<DialogService> dialogs, AliveFlag alive)
	: dialogs_(std::move(dialogs)), alive_(std::move(alive))
{
}

void NativePicker::pick(DialogSelection (DialogService::*request)(), PathHandler handler)
{
	if (open_)
		return;
	open_ = true;
	runInBackground(alive_, [dialogs = dialogs_, request] { return (*dialogs.*request)(); },
		[this, handler = std::move(handler)](const DialogSelection &selection) {
			open_ = false;
			handler(selection);
		});
}

void NativePicker::pickDirectory(PathHandler handler)
{
	pick(&DialogService::selectDirectory, std::move(handler));
}

void NativePicker::pickTorrentFile(PathHandler handler)
{
	pick(&DialogService::openTorrentFile, std::move(handler));
}

DialogCoordinator::DialogCoordinator(TorrentManager &torrents, NativePicker &picker, MainWindow &window,
	AliveFlag alive, std::function<std::string()> defaultDirectory, std::function<void()> changed, Notify notify)
	: torrents_(torrents), picker_(picker), window_(window), alive_(std::move(alive)),
	  defaultDirectory_(std::move(defaultDirectory)), changed_(std::move(changed)), notify_(std::move(notify))
{
}

bool DialogCoordinator::isOpen() const
{
	return window_.global<DialogStore>().get_open() != DialogKind::None;
}

void DialogCoordinator::showMessage(NoticeLevel level, const std::string &message)
{
	const auto &store = window_.global<DialogStore>();
	store.set_message_level(level);
	store.set_message(toSharedString(message));
}

void DialogCoordinator::show(DialogKind kind)
{
	if (kind == DialogKind::AddTorrent)
		openAdd({});
	else
		window_.global<DialogStore>().set_open(kind);
}

void DialogCoordinator::close()
{
	window_.global<DialogStore>().set_open(DialogKind::None);
}

void DialogCoordinator::openAdd(const std::string &source, const std::string &summary)
{
	const auto &store = window_.global<DialogStore>();
	store.set_directory(toSharedString(defaultDirectory_()));
	store.set_start_paused(false);
	store.set_sequential(false);
	setSource(source);
	if (!summary.empty())
		store.set_summary(toSharedString(summary));
	store.set_open(DialogKind::AddTorrent);
}

void DialogCoordinator::setSource(const std::string &source)
{
	window_.global<DialogStore>().set_source(toSharedString(source));
	sourceEdited(source);
}

void DialogCoordinator::sourceEdited(const std::string &value)
{
	const std::string source = trimmed(value);
	const auto &store = window_.global<DialogStore>();
	showMessage(NoticeLevel::Info, {});
	store.set_summary(toSharedString(Utils::isMagnetUri(source) ? describeMagnet(source) : std::string()));
	if (!source.ends_with(".torrent"))
		return;

	struct Inspection
	{
		Result result = Result::Success();
		TorrentFileSummary summary;
	};
	runInBackground(alive_, [source] {
		Inspection inspection;
		inspection.result = TorrentManager::inspectTorrentFile(source, inspection.summary);
		return inspection;
	}, [this, source](const Inspection &inspection) {
		const auto &store = window_.global<DialogStore>();
		// The user may have typed something else, or closed the dialog.
		if (!isOpen() || trimmed(toStdString(store.get_source())) != source)
			return;
		if (!inspection.result)
		{
			showMessage(NoticeLevel::Warning, inspection.result.message);
			return;
		}
		const auto &summary = inspection.summary;
		store.set_summary(toSharedString(summary.name + " – "
			+ Presentation::UiFormatters::formatBytes(summary.totalSize) + ", " + std::to_string(summary.fileCount)
			+ (summary.fileCount == 1 ? " file" : " files")));
	});
}

void DialogCoordinator::browseSource()
{
	picker_.pickTorrentFile([this](const DialogSelection &selection) {
		if (window_.global<DialogStore>().get_open() != DialogKind::AddTorrent)
			return;
		if (selection.status == DialogSelectionStatus::Selected && selection.path)
			setSource(selection.path->string());
		else if (selection.status != DialogSelectionStatus::Cancelled)
			showMessage(NoticeLevel::Warning, selection.message);
	});
}

void DialogCoordinator::browseDirectory()
{
	const auto dialog = window_.global<DialogStore>().get_open();
	picker_.pickDirectory([this, dialog](const DialogSelection &selection) {
		// Another dialog may have replaced the one that asked.
		if (window_.global<DialogStore>().get_open() != dialog)
			return;
		if (selection.status == DialogSelectionStatus::Selected && selection.path)
			window_.global<DialogStore>().set_directory(toSharedString(selection.path->string()));
		else if (selection.status != DialogSelectionStatus::Cancelled)
			showMessage(NoticeLevel::Warning, selection.message);
	});
}

void DialogCoordinator::confirmAdd()
{
	const auto &store = window_.global<DialogStore>();
	const std::string source = trimmed(toStdString(store.get_source()));
	if (source.empty())
	{
		showMessage(NoticeLevel::Error, "Enter a magnet link or choose a .torrent file.");
		return;
	}
	std::string directory = trimmed(toStdString(store.get_directory()));
	if (directory.empty())
		directory = defaultDirectory_();
	TorrentAddOptions options;
	options.startPaused = store.get_start_paused();
	options.sequential = store.get_sequential();
	const Result result = Utils::isMagnetUri(source) ? torrents_.addMagnetTorrent(source, directory, options)
		: torrents_.addTorrent(source, directory, options);
	if (!result)
	{
		showMessage(NoticeLevel::Error, result.message);
		return;
	}
	close();
	if (notify_)
		notify_({Presentation::NotificationSeverity::Success, "Torrent added", toStdString(store.get_summary())});
	changed_();
}
} // namespace SlintUi
