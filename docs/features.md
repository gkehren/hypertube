# Features and status

This page is an evidence-based status matrix. `Implemented` means the behavior
is available through the current application flow. `Partial` means code exists
but the user-facing flow, persistence, or hardening is incomplete.

## Current capabilities

| Area | Capability | Status | Evidence | Limitations or next step |
| --- | --- | --- | --- | --- |
| UI | Torrents, search, saved results, log, and preferences in one window, with a native menu bar | Implemented | `ui/`, `SlintAppController` | Screen-reader and platform runtime validation remain ongoing. |
| UI | Resizable sidebar and details, both collapsible, with columns that adapt from 760×560 upward | Implemented | `ui/main-window.slint`, `ui/components/torrent-table.slint` | Columns cannot be reordered by hand. |
| UI | Eight themes, including one that follows the system and one in high contrast | Implemented | `ui/theme.slint`, `ThemeTest` | Every text color meets WCAG AA, checked by the test. |
| UI | Keyboard shortcuts for every main action, listed in the Help menu | Implemented | `ui/main-window.slint`, `ui/views/dialogs.slint` | Shortcuts cannot be changed. |
| UI | Notifications for finished downloads, moved data, reached ratios, and failures | Implemented | `NotificationController` | Shown inside the window only, not by the operating system. |
| Torrents | Add `.torrent` files and magnet links, with the folder, paused state, and download order chosen first | Implemented | `DialogCoordinator`, `TorrentManager` | Metadata acquisition is network-dependent for magnets. Files cannot be dropped on the window. |
| Torrents | Open magnets and `.torrent` files from the command line, with a single running instance | Implemented | `SingleInstance`, `SlintAppController` | No installer registers file or magnet associations on Windows or macOS. |
| Torrents | BitTorrent v1/v2 identity and duplicate prevention | Implemented | `TorrentManager`, `torrent_tests` | Hybrid torrents follow libtorrent identity semantics. |
| Torrents | Pause, resume, force-start, recheck, queue, reannounce, and removal, on one or many torrents | Implemented | `TorrentUiController`, `TorrentManager` | Failures are reported per torrent; removal keeps the data unless asked otherwise. |
| Torrents | Move the data of a torrent to another folder | Implemented | `TorrentManager::moveStorage` | An existing file at the destination is never overwritten. |
| Torrents | Files with priorities and folders, peers, trackers that can be added and removed, and a map of the pieces | Implemented | `TorrentDetailsPresenter`, `ui/views/details-view.slint` | Peers cannot be banned by hand. |
| Torrents | Per-torrent speed limits and sequential download | Implemented | `DetailsUiController` | |
| Torrents | Open data location, copy magnet, and media preview | Implemented | `SystemOpener`, `SystemUtils` | OS integration varies by platform. Scripts, HTML, SVG, and XML files are not previewable because the default application may execute them. |
| Torrents | Filter by name and by state, and sort by any column | Implemented | `TorrentListPresenter` | Categories are based on current torrent status. |
| Engine | Listening port, connection limit, active downloads and seeds, and a share ratio that stops seeding | Implemented | `TorrentManager::configureEngine`, Preferences | The ratio applies to every torrent. |
| Bandwidth | Global limits, named profiles, a weekly schedule, and a temporary choice from the status bar | Implemented | `BandwidthController`, `unit_tests` | Rules follow local time. |
| Automation | Watched folders that add new `.torrent` files, then keep, archive, or delete them | Implemented | `WatchedFolderService`, `unit_tests` | Folders are polled every two seconds, which also works on network shares. |
| Search | torrents-csv and configurable Torznab search | Implemented | `SearchEngine`, Preferences, `search_tests` | Jackett/Prowlarr remains an external local service. |
| Search | Pagination, deduplication, sortable columns, URL encoding, cancellation, and recent searches | Implemented | `SearchEngine`, `SearchPresenter` | One active search is supported at a time. |
| Search | Saved results, and a mark on the results that are already in the list | Implemented | `SearchUiController`, `SearchPresenter` | Stored locally in settings data. |
| Persistence | Versioned JSON settings, migrations, atomic saves, and backup recovery | Implemented | `ConfigManager`, `config_tests` | Future schema changes require migration tests. |
| Persistence | Periodic torrent, search, favorites, history, settings, and UI-state saves | Implemented | `App`, Slint timers, persistence controllers | Resume data is bounded. |
| Runtime | Per-user and portable data locations | Implemented | `AppPaths` | Portable mode uses a marker beside the executable. |
| Diagnostics | Structured file logging, and a log view with levels, a text filter, and a report to export | Implemented | `Logger`, `LogUiController` | The report leaves out credentials; check it before sharing it. |
| Proxy | Validated SOCKS5/HTTP proxy for search and torrent traffic | Implemented | Preferences, `SearchEngine`, `TorrentManager` | End-to-end behavior depends on the configured proxy. |
| Security | Native credential storage for API keys and proxy passwords | Implemented | `CredentialStore` | Linux requires an unlocked Secret Service keyring. |

## Planned product work

- notifications of the operating system;
- files dropped on the window;
- IP blocklists and manual peer bans;
- RSS feeds and plugin support;
- file and magnet associations registered by an installer.

Planned work should move to the current-capabilities table only after the
user-facing path, error handling, persistence impact, and tests are verified.
