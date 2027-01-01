#pragma once

#include "main-window.h"

#include <slint.h>

#include <vector>

namespace SlintUi
{
// Creates the main window and keeps it until the process ends.
//
// With a native menu bar, Slint 1.17.1 crashes when it destroys a window: the
// window releases the menu after the renderer that the menu still uses. That
// would happen on exit, before the torrents are saved. Hiding the window is
// enough to close it.
inline slint::ComponentHandle<MainWindow> createMainWindow()
{
	// Never destroyed, unlike a static object.
	static auto &windows = *new std::vector<slint::ComponentHandle<MainWindow>>();
	windows.push_back(MainWindow::create());
	return windows.back();
}
} // namespace SlintUi
