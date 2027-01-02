# Hypertube

Hypertube is a cross-platform C++20 BitTorrent desktop client using libtorrent,
cURL, nlohmann/json, and Slint.

It adds torrent files and magnet links, shows their files, peers, trackers, and
pieces, and searches torrents-csv or a Torznab service. Speed limits can follow
a weekly schedule, watched folders add new torrent files by themselves, and
everything is restored at the next start. The interface has eight themes, works
from the keyboard, and fits windows from 760×560 upward.

## Quick start

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j2
ctest --test-dir build --output-on-failure
./build/hypertube
```

The Slint preview compiler check is registered in CTest. The first CMake
configure may download missing dependencies. Platform package prerequisites
are documented in [docs/build.md](docs/build.md). Release packages use a
portable CPU baseline; optional native-ISA and Slint renderer comparison builds
are development tools documented in the same guide.

## Documentation

The complete documentation is maintained in [`docs/`](docs/):

- [Getting started](docs/getting-started.md)
- [Features and status](docs/features.md)
- [Configuration and data](docs/configuration.md)
- [Architecture](docs/architecture.md)
- [Build system](docs/build.md)
- [Testing](docs/testing.md)
- [Renderer evaluation](docs/renderer-evaluation.md)
- [Build and release](docs/release.md)
- [Troubleshooting](docs/troubleshooting.md)
- [Security and privacy](docs/security.md)
- [Contributing](docs/contributing.md)

For AI-agent operating instructions, see [AGENTS.md](AGENTS.md).

## Project status

The current feature state, evidence, limitations, and planned work are maintained
in [docs/features.md](docs/features.md).

## License

Hypertube is released under the [GNU General Public License v3.0](LICENSE).
For third-party software attributions and licenses, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [docs/licensing.md](docs/licensing.md).
