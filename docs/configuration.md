# Configuration and data

Hypertube stores settings, torrent restoration state, search history, favorites, cache data, and diagnostics outside the source tree by default.

## Directory selection

`Utils::AppPaths` selects directories at runtime.

| Platform | Configuration | Data | Cache |
| --- | --- | --- | --- |
| Linux | `$XDG_CONFIG_HOME/hypertube` or `~/.config/hypertube` | `$XDG_DATA_HOME/hypertube` or `~/.local/share/hypertube` | `$XDG_CACHE_HOME/hypertube` or `~/.cache/hypertube` |
| macOS | `~/Library/Application Support/Hypertube` | `~/Library/Application Support/Hypertube` | `~/Library/Caches/Hypertube` |
| Windows | `%APPDATA%/Hypertube` | `%LOCALAPPDATA%/Hypertube` | `%LOCALAPPDATA%/Hypertube/cache` |

If the relevant environment variables are unavailable, the application uses safe platform or executable-directory fallbacks. `AppPaths::ensureDirectories()` creates the required directories during startup.

## Portable mode

Portable mode is enabled when `HYPERTUBE_PORTABLE=1` or when `portable.mode` exists next to the Hypertube executable.

```text
<executable-directory>/config/settings.json
<executable-directory>/config/torrents.json
<executable-directory>/data/hypertube.log
<executable-directory>/cache/
```

Portable mode is intended for a self-contained distribution. It should not be used in a directory where the user cannot write configuration and data.

## `settings.json`

The current settings schema is version 3. Version 1 files are migrated by adding the nested UI layout defaults, and version 2 files by adding the connection, queue, bandwidth, and watched folder defaults. Existing values are kept:

```json
{
  "version": 3,
  "settings": {
    "speed_limits": {
      "download": 0,
      "upload": 0
    },
    "download_path": "~/Downloads",
    "enable_dht": true,
    "enable_upnp": true,
    "enable_natpmp": true,
    "search": {
      "torznab_enabled": false,
      "torznab_url": "http://127.0.0.1:9696/api/v1/indexer/all/results/torznab/api"
    },
    "proxy": {
      "enabled": false,
      "type": "socks5",
      "host": "127.0.0.1",
      "port": 1080,
      "username": ""
    },
    "connection": {
      "listen_port": 6881,
      "max_connections": 200
    },
    "queue": {
      "max_active_downloads": 3,
      "max_active_seeds": 5,
      "seed_ratio_percent": 0
    },
    "bandwidth": {
      "schedule_enabled": true,
      "profiles": [
        { "id": "profile-1", "name": "Work hours", "download": 1048576, "upload": 262144 }
      ],
      "rules": [
        { "days": 31, "start": 540, "end": 1080, "profile": "profile-1", "enabled": true }
      ]
    },
    "watched_folders": [
      {
        "path": "/home/user/Torrents",
        "download_path": "",
        "action": "archive",
        "archive_path": "",
        "enabled": true,
        "recursive": false,
        "start_paused": false
      }
    ]
  }
}
```

| Field | Type | Meaning |
| --- | --- | --- |
| `version` | integer | Configuration schema version. |
| `settings.speed_limits.download` | non-negative integer | Download limit in bytes per second; `0` means unlimited. |
| `settings.speed_limits.upload` | non-negative integer | Upload limit in bytes per second; `0` means unlimited. |
| `settings.download_path` | string | Default directory for torrent data. |
| `settings.enable_dht` | boolean | Enable DHT peer discovery. |
| `settings.enable_upnp` | boolean | Enable UPnP port mapping. |
| `settings.enable_natpmp` | boolean | Enable NAT-PMP port mapping. |
| `settings.search.torznab_enabled` | boolean | Use the configured Torznab endpoint instead of torrents-csv. A failure is reported; the query is never sent to torrents-csv. |
| `settings.search.torznab_url` | string | HTTP(S) Jackett/Prowlarr Torznab endpoint. |
| `settings.proxy.enabled` | boolean | Route both search HTTP and BitTorrent traffic through the proxy. If the proxy settings are invalid at startup, the application stays offline until they are fixed in Preferences. |
| `settings.proxy.type` | string | `socks5` or `http`. |
| `settings.proxy.host` | string | Proxy hostname or IP address. |
| `settings.proxy.port` | integer | Proxy port from 1 to 65535. |
| `settings.proxy.username` | string | Optional non-secret proxy username. |
| `settings.connection.listen_port` | integer | Port for incoming peers, from 1 to 65535. |
| `settings.connection.max_connections` | integer | Largest number of peers for all torrents together, from 2 to 65535. |
| `settings.queue.max_active_downloads` | integer | Downloads at the same time, from 1 to 1000. The others wait for their turn. |
| `settings.queue.max_active_seeds` | integer | Complete torrents shared at the same time, from 1 to 1000. |
| `settings.queue.seed_ratio_percent` | integer | Share ratio, in percent, at which a torrent stops seeding; `0` never stops. |
| `settings.bandwidth.schedule_enabled` | boolean | Apply the weekly rules. |
| `settings.bandwidth.profiles` | array | Up to 32 named pairs of limits, in bytes per second; `0` means unlimited. |
| `settings.bandwidth.rules` | array | Up to 64 rules. `days` is a bit mask that starts with Monday (`1`) and ends with Sunday (`64`). `start` and `end` are minutes since midnight in local time; an end that is not after the start belongs to the next day. The first matching rule applies, and the global limits apply outside the rules. |
| `settings.watched_folders` | array | Up to 32 folders whose new `.torrent` files are added. `download_path` is empty for the default folder. `action` is `keep`, `archive`, or `delete` and applies once the torrent is accepted. An empty `archive_path` means an `imported` folder inside the watched one. |

A profile, a rule, or a folder that cannot be used is left out without
discarding the others, and an unknown `action` keeps the file.

Torznab API keys and proxy passwords are not stored in this file. Preferences writes them to Windows Credential Manager, macOS Keychain, or Linux Secret Service. Linux needs the `secret-tool` command and an unlocked keyring. `HYPERTUBE_TORZNAB_API_KEY` remains a startup-only fallback when no stored Torznab key exists.

Older unversioned configurations are treated as version 0 and migrated to the current structure. Missing defaults are filled by `ConfigManager`, and a setting with an unusable type is replaced by its default without discarding the others. Proxy settings are the exception: if they cannot be read, the proxy stays enabled rather than being silently turned off, and the application stays offline when no usable host remains; invalid values do not replace a valid backup candidate with defaults without first attempting recovery.

The Preferences view edits a draft: nothing applies before **Save changes**,
except the theme, and a field that cannot be used shows its error next to it.
Speed limits are written with a unit, such as `500 KB/s` or `2 MB/s`, where 1 KB
is 1024 bytes as in the rest of the interface. `KiB/s`, `MiB/s`, and `GiB/s`
mean the same, a number alone is in bytes per second, and `0` means unlimited.
The test of the search service requests its capabilities endpoint,
and the test of the proxy performs an independent HTTPS probe through the
proxy. Both operations use the current form values and stored secrets without
committing them, report the measured latency on success, and can be cancelled.
The proxy test remains available when Torznab is disabled.

The **System** theme follows the native appearance backend and updates while
Hypertube is running. For deterministic smoke tests or support diagnostics,
`HYPERTUBE_SYSTEM_THEME=light` or `HYPERTUBE_SYSTEM_THEME=dark` overrides the
detected appearance. Native detection uses Windows Personalization, macOS
`AppleInterfaceStyle`, and GNOME/KDE desktop settings on Linux; an unavailable
backend falls back to the dark theme.

Older unversioned configurations are treated as version 0 and migrated to the current structure. Missing defaults are filled by `ConfigManager`; invalid values do not replace a valid backup candidate with defaults without first attempting recovery.

## `torrents.json`

Torrent restoration state has this shape:

```json
{
  "version": 2,
  "torrents": [
    {
      "magnet_uri": "magnet:?xt=urn:btih:...",
      "save_path": "/path/to/downloads",
      "torrent_path": "/path/to/file.torrent",
      "resume_data": "646..."
    }
  ]
}
```

`magnet_uri` identifies a magnet torrent, `save_path` identifies the data directory, `torrent_path` is optional when the torrent was added from a file, and `resume_data` is bounded hex-encoded libtorrent fast-resume state. `resume_data` also embeds the torrent metadata, so a completed torrent can seed again without waiting for peers. A torrent that cannot be restored, for example because its drive is missing, stays in the file and is retried at the next start. Invalid resume data is ignored while a valid magnet or torrent-file identity remains usable. Torrent state is refreshed periodically and once more during orderly shutdown.

## Favorites and history

Favorites and search history are persisted through the settings configuration. `SearchEngine` takes synchronized snapshots before passing them to `ConfigManager` so asynchronous saves never read mutable vectors concurrently.

## Atomic writes and recovery

Configuration saves use a temporary file, flush it, retain the previous valid file as `<path>.bak`, and replace the target. On startup, the primary file is tried first, followed by the backup when the primary is missing, malformed, or fails schema validation. If neither torrent list can be read, both files are renamed with a `.corrupt-<timestamp>` suffix instead of being overwritten. If they cannot be renamed, the torrent list is not saved until they can.

Recovery behavior:

1. Use a valid primary candidate.
2. If the primary cannot be parsed or validated, use a valid `.bak` candidate.
3. Log that recovery occurred.
4. Use defaults only when no usable candidate remains.

Do not edit live user files while the application is running unless you have a backup. When reporting a persistence problem, preserve the primary, `.bak`, and log files for diagnosis.
