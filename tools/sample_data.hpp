#pragma once

#include "main-window.h"

// Fills the stores of a window the way the controllers do, for the tools that
// render it without any service behind.
namespace SampleData
{
void fill(const MainWindow &window);
// A long list, to check that only the visible rows cost something.
void fillManyTorrents(const MainWindow &window, int count);
void clearTorrents(const MainWindow &window);
} // namespace SampleData
