# Getting started

Hypertube is a cross-platform C++20 desktop BitTorrent client with a Slint
desktop interface.

## Prerequisites

You need:

- a C++20 compiler;
- CMake 3.21 or newer;
- Rust 1.88 or newer and Fontconfig development files on Linux;
- libtorrent-rasterbar and cURL development files;
- a network connection on the first configure if CMake downloads dependencies.

Platform-specific package commands are maintained in [Build](build.md).

## Build and launch

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j2
./build/hypertube
```

Run the tests before launching a new build:

```sh
ctest --test-dir build --output-on-failure
```

## Add and manage a torrent

1. Start Hypertube.
2. Choose **Add torrent**, then paste a magnet link or browse for a `.torrent` file. With the list focused, Ctrl/Cmd+V does both steps for a copied link.
3. Choose the folder for the data, and whether the torrent starts paused or downloads in order.
4. Use the list to pause, resume, inspect, filter, or remove torrents. Ctrl/Cmd-click toggles selection, Shift-click selects a visible range, and Ctrl/Cmd+A selects all visible torrents for bulk actions.
5. Use the details under the list to see the files, peers, and trackers, choose file priorities, set limits for one torrent, or move its data.

**Help > Keyboard shortcuts** lists every shortcut.

`hypertube` also accepts magnet URIs and `.torrent` paths as arguments, which is
how a Linux desktop entry opens them:

```sh
./build/hypertube "magnet:?xt=urn:btih:..." file.torrent
```

Each item opens the add dialog and waits for your confirmation. Only one
instance runs per configuration directory: a second launch hands its items to
the first one and exits.

Torrent state and bounded fast-resume data are persisted periodically and during
orderly shutdown, then restored at the next startup when the saved entries are
valid.

## Search, favorites, and history

The Search view uses the active registered search provider. Search supports
pagination, cancellation, history, and favorites. Selecting a result opens the
save-path flow before the torrent is added.

Preferences can switch search to a local Jackett/Prowlarr Torznab endpoint or
route search and BitTorrent traffic through an HTTP or SOCKS5 proxy. Secrets
are stored in the operating-system credential store and are never displayed in
plain text. Preferences can test each network path before you save a
configuration. A test can be cancelled, and its success message includes the
measured latency.

## Speed limits and automation

- **Preferences > Speed** holds the normal limits, such as `500 KB/s` or
  `2 MB/s`, named profiles, and a weekly schedule that picks a profile. The
  speed limit in the status bar applies a profile, or no limit, for a while.
  Rules follow the clock of the computer: when the time changes in spring, the
  skipped hour does not occur, and in autumn the repeated hour matches twice.
- **Preferences > Automation** holds the watched folders. Each new `.torrent`
  file in one of them is added by itself, then kept, archived, or deleted.
- **Preferences > General** sets how many torrents run at the same time, and the
  share ratio at which they stop.

## Portable mode

Set the environment variable or create a marker next to the executable:

```sh
HYPERTUBE_PORTABLE=1 ./build/hypertube
```

or:

```sh
touch build/portable.mode
./build/hypertube
```

Portable mode stores configuration under the executable directory's `config`,
runtime data under `data`, cache files under `cache`, and diagnostics at
`data/hypertube.log`.

## User data and diagnostics

The application creates its platform-specific directories on startup. The
in-app Log view shows recent structured diagnostics and exports a report. The persistent log path
and recovery behavior are documented in [Configuration and data](configuration.md).
