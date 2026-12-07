# morfUpdate

*Read in another language: **English** (this document) · [Français](README.fr.md).*

[![Version](https://img.shields.io/badge/version-0.11.1-blue)](CHANGELOG.md)
![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus)
![Qt](https://img.shields.io/badge/Qt-6-41CD52?logo=qt)
![Build](https://img.shields.io/badge/CMake-3.21+-064F8C?logo=cmake)
![License](https://img.shields.io/badge/License-GPL--3.0--only-blue)

**Shared C++ update-checking library and local verified update agent** for
morfSystem applications.

It compares the installed version against the latest published version and
**notifies** the user - without ever installing anything silently.

## Two separate layers

| Layer | CMake target | Dependencies | Role |
|---|---|---|---|
| **Core** | `morfUpdate::morfUpdate` | Qt Core + Network | compare versions, query the source |
| **UI** (optional) | `morfUpdate::Widgets` | + Qt Widgets | notification dialog |

The core does not depend on Widgets: usable in a headless service, or with your
own UI. The Widgets layer provides a ready-made dialog.

## Pluggable source

`UpdateChecker` queries an `IUpdateSource`. Provided by default:

- **`GitHubReleaseSource`** - GitHub Releases API (`/releases/latest`, or the list
  when pre-releases are included). Optional token for private repos / rate limit.

You can plug in your own source (self-hosted JSON manifest, test stub…) by
implementing `IUpdateSource` - see the `StubSource` example in
[examples/minimal/main.cpp](examples/minimal/main.cpp).

## Version comparison

`Version` handles `major.minor.patch`, tolerates a `v` prefix (`v1.4.2`) and
treats a pre-release as earlier than the stable of the same number
(`1.5.0-beta < 1.5.0`).

## Usage

### Simplest - check and notify (UI)

```cpp
#include <morfupdate/UpdateDialog.h>

morfupdate::morfUpdateConfig cfg;
cfg.owner = "morfredus";
cfg.repo  = "SiteWatch";
cfg.currentVersion = SITEWATCH_VERSION;   // macro already defined by CMake

// At startup: silent if up to date. On a "Check for updates" menu item:
// pass false to also show "up to date" / errors.
morfupdate::checkAndNotify(this, "SiteWatch", cfg, /*silentIfUpToDate=*/true);
```

### Without UI - drive it yourself (core only)

```cpp
#include <morfupdate/UpdateChecker.h>

auto* checker = new morfupdate::UpdateChecker(cfg, this);
connect(checker, &morfupdate::UpdateChecker::updateAvailable, this,
        [](const morfupdate::ReleaseInfo& info) {
            qInfo() << "New version:" << info.version.toString();
        });
connect(checker, &morfupdate::UpdateChecker::upToDate, this, [] { /* ... */ });
connect(checker, &morfupdate::UpdateChecker::checkFailed, this,
        [](const QString& e) { qWarning() << e; });
checker->checkForUpdates();   // asynchronous, non-blocking
```

Detailed integration guide (CMake + where to call it):
**[docs/fr/INTEGRATION.md](docs/fr/INTEGRATION.md)** *(FR)*.

## Building

```sh
cmake --preset mingw      # or linux / linux-arm64
cmake --build --preset mingw
```

In a standalone build, `morfupdate_demo` (console) and `morfupdate_widget_demo`
(dialog preview) are compiled.

## Try it

```sh
# Deterministic offline check (stub source)
./build-mingw/examples/minimal/morfupdate_demo

# Real GitHub check
./build-mingw/examples/minimal/morfupdate_demo github morfredus SiteWatch 0.0.1

# Dialog preview
./build-mingw/examples/widget/morfupdate_widget_demo
```

## Local update agent

`morfupdate-agent` binds only to `127.0.0.1:8794`. On a trusted LAN, it accepts
requests forwarded by the local morfMonitor without a user-managed token. The
agent accepts only a configured project and version, records an asynchronous operation, validates the GitHub release tag,
manifest and SHA-256 before invoking the platform installer. It never accepts a
client-provided command, URL or path.

It can also restart a declared service (`POST /api/v1/restart`) and install a
non-compiled project from a `source-bundle` archive (Linux), and update a **git
clone tool** (morfTools, morfPackages; `clone_targets` list of the configuration):
the agent fast-forwards the clone to the release tag after checking the origin,
the working tree and the downgrade rule, and resets it to the starting commit if
the `VERSION` file does not announce the requested version. Vendored libraries
(morfBeacon, morfDeploy) have no target: they are aligned when the projects
embedding them are updated.

By default it refuses to update **itself**. On Linux this can be enabled by
declaring a `morfUpdate` target with `"self": true`: the agent then switches to a
two-phase succession (it stages the new and rollback packages, hands off to a
**detached systemd applier** outside its own cgroup, and the successor validates
its running version and health before the operation is marked succeeded or rolled
back). Keep it enabled only on a test bench until the path is proven on real
hardware.

Its contract and the required platform configuration are documented in
[docs/fr/AGENT-CONTRACT.md](docs/fr/AGENT-CONTRACT.md).

## Desktop behaviour

The desktop dialog opens the release page. Installation stays delegated to the
local agent, which performs explicit verification before it can act.

## Documentation

The in-depth guides are in **French** under [`docs/fr/`](docs/fr/README.md); an
English index is at [`docs/en/`](docs/en/README.md).

| Document | Contents |
|---|---|
| [docs/fr/ARCHITECTURE.md](docs/fr/ARCHITECTURE.md) *(FR)* | The classes (Version, IUpdateSource, GitHubReleaseSource, UpdateChecker, UpdateDialog) |
| [docs/fr/INTEGRATION.md](docs/fr/INTEGRATION.md) *(FR)* | Integrating morfUpdate into an application |
| [CHANGELOG.md](CHANGELOG.md) | Version history |
| [ROADMAP.md](ROADMAP.md) | Planned work |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Contribution guide |

## Continuous integration

GitHub Actions workflows live in `.github/workflows/` (generated by the morfTools script
`gen-ci-workflows.py`):

- **`ci.yml`**: on every push to a branch (so on the merge into `main`), on a `v*` tag whose
  commit has no successful run yet, and on pull requests from forks, builds and runs the tests on
  Ubuntu 24.04 (Qt 6.4), Linux arm64 and Windows (MSYS2 UCRT64). Documentation-only changes skip it and an outdated run is cancelled by a
  newer commit.
- **`packages.yml`**: on the same triggers or a manual run (*Actions > Packages > Run
  workflow*), builds the `.deb` amd64, the `.deb` arm64 and the Windows packages. Packages are workflow artifacts kept 14 days; releases are
  published by the morfSystem tooling, which downloads the packages of the run of the released
  commit and never builds them locally.

## License

Distributed under the [GPL-3.0-only license](LICENSE). © 2026 morfredus.
