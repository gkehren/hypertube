#pragma once

#include "BackgroundTask.hpp"
#include "DialogService.hpp"
#include "SlintControllerFacades.hpp"
#include "TorrentManager.hpp"
#include "main-window.h"

#include <functional>
#include <memory>
#include <string>

namespace SlintUi
{
using PathHandler = std::function<void(const DialogSelection &)>;

// Opens the native pickers without blocking the window.
class NativePicker
{
public:
	NativePicker(std::shared_ptr<DialogService> dialogs, AliveFlag alive);

	// The handler runs on the UI thread. A request made while a picker is open
	// is ignored.
	void pickDirectory(PathHandler handler);
	void pickTorrentFile(PathHandler handler);

private:
	void pick(DialogSelection (DialogService::*request)(), PathHandler handler);
	std::shared_ptr<DialogService> dialogs_;
	AliveFlag alive_;
	bool open_ = false;
};

// The dialog that adds a torrent, and what the dialogs have in common.
class DialogCoordinator
{
public:
	DialogCoordinator(TorrentManager &torrents, NativePicker &picker, MainWindow &window, AliveFlag alive,
		std::function<std::string()> defaultDirectory, std::function<void()> changed, Notify notify);

	void show(DialogKind kind);
	void close();
	bool isOpen() const;

	// Shows a magnet link or a .torrent path that came from a search result or
	// from the system. Adding it still needs a confirmation, since any web page
	// can send one.
	void openAdd(const std::string &source, const std::string &summary = {});
	void sourceEdited(const std::string &source);
	void browseSource();
	void browseDirectory();
	void confirmAdd();

private:
	void showMessage(NoticeLevel level, const std::string &message);
	void setSource(const std::string &source);

	TorrentManager &torrents_;
	NativePicker &picker_;
	MainWindow &window_;
	AliveFlag alive_;
	std::function<std::string()> defaultDirectory_;
	std::function<void()> changed_;
	Notify notify_;
};
} // namespace SlintUi
