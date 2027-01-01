# Architecture

Hypertube is a single desktop process with shared torrent, search, persistence,
and a Slint interface.

## Component overview

```mermaid
flowchart TD
    Main[src/main.cpp] --> App[App]
    App --> Presenters[Presentation controllers and presenters]
    Presenters --> Slint[Slint controller and views]
    App --> Config[ConfigManager]
    App --> Torrents[TorrentManager]
    App --> Search[SearchEngine]
    Slint --> Torrents
    Slint --> Search
    Search --> Config
    Torrents --> Libtorrent[libtorrent session]
    Search --> Curl[cURL HTTP client]
    Config --> Json[nlohmann/json files]
    Config --> Logger[Logger]
    App --> Paths[AppPaths]
    Paths --> Filesystem[User or portable directories]
```

## Responsibilities

### Application lifecycle

`main.cpp` initializes cURL globally, constructs `App`, binds the Slint
controller, runs the Slint event loop, and shuts services down in order. `App`
creates runtime directories, initializes logging, loads settings and torrents,
and is the sole owner of final service persistence during shutdown (`App::shutdown()`).
`SlintAppController::stop()` is restricted to UI-specific finalization (stopping timers,
flushing UI layout state, and completing pending preference transactions).

### UI layer

`SlintAppController` owns lifetime and callback wiring. Refresh work is split
between `TorrentRefreshCoordinator`, `DetailsRefreshCoordinator`,
`SearchRefreshCoordinator`, `LogRefreshCoordinator`, and
`NotificationController`; each coordinator owns its revision and cadence.
Periodic refreshes update models in place and only where rows differ, because
any model or property change redraws the window.
Specialized Slint views cover the shell, torrent table, details, search,
preferences, and diagnostics. Rendering and UI mutation stay on the main thread
while blocking service work runs behind owned asynchronous snapshots.

### TorrentManager

`TorrentManager` owns the libtorrent session and maps of handles and torrent
file paths. It provides torrent operations, speed limits, sequential-download
configuration, proxy configuration, alert polling, and cached status.

- `stateMutex` protects torrent maps and related state;
- `cacheMutex` protects the status cache;
- `getTorrentSnapshot()` provides persistence/UI-safe copies;
- status refresh is bounded by a configurable cache interval.

### SearchEngine

`SearchEngine` owns provider registration, active-provider selection, HTTP
search, pagination, cancellation, history, favorites, retries, and a bounded
in-memory cache. A failing provider is reported, never replaced by another one.
Search requests validate TLS peers and hosts, encode query parameters, and
expose cancellation to the cURL progress callback.

### ConfigManager

`ConfigManager` owns JSON schema handling, migration, atomic writes, backup
recovery, favorites/history persistence, and the asynchronous save queue. Save
requests contain snapshots, so the worker never copies live configuration while
another thread mutates it.

## Startup and shutdown

```mermaid
sequenceDiagram
    participant M as main
    participant A as App
    participant P as AppPaths
    participant L as Logger
    participant C as ConfigManager
    participant T as TorrentManager
    participant S as SearchEngine
    participant U as SlintAppController

    M->>A: construct
    A->>P: ensureDirectories
    A->>L: initialize log path
    A->>C: load settings and torrent configuration
    A->>T: apply discovery, limits, proxy, and restored torrents
    A->>S: configure search, favorites, and history
    M->>U: bind and start
    loop event loop and timers
        U->>T: read snapshots and status cache
        U->>S: submit or consume search state
    end
    U-->>A: shutdown requested
    A->>T: collect bounded fast-resume snapshots
    A->>C: enqueue torrent and settings snapshots
    A->>C: waitForAsyncOperations
    A-->>M: destroy and clean up
```

## Build target boundaries

The CMake project builds:

- `hypertube_utils`: paths, logger, credential storage, string helpers, and system helpers;
- `hypertube_config`: configuration and persistence service;
- `hypertube_torrent`: libtorrent session and torrent operations;
- `hypertube_search`: search provider and HTTP service;
- `hypertube_presentation`: toolkit-neutral DTOs, presenters, and persistence controllers;
- `hypertube_slint_models`: Slint model adapters for stable row and log updates;
- `hypertube_slint_controller`: Slint-facing controllers, refresh coordination, and dialogs;
- `hypertube`: the Slint application executable;
- `unit_tests`, `config_tests`, `search_tests`, `torrent_tests`, `slint_model_tests`, and `slint_controller_tests`;
- `slint-renderer-benchmark`: an opt-in redraw workload shared by the software and FemtoVG validation targets;
- `torrent-presentation-benchmark`: an opt-in synthetic workload for cached torrent-row presentation.

Transient user feedback uses `Presentation::UiNotification` and its bounded
`NotificationQueue`. Slint projects the current notification into the shared
toast overlay; contextual details and long-lived form state remain in their
respective view models.

New services should be isolated behind a small library when they need independent
tests. UI code should depend on service interfaces and immutable snapshots, not
implementation details of persistence or libtorrent internals.
