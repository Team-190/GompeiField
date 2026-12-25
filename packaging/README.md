# Packaging

Install packages for the hub and the dashboard, on each OS ([`CMakeLists.txt`](CMakeLists.txt) has the install rules and CPack settings).

| Package | Linux (Ubuntu 26.04) | Windows |
|---|---|---|
| Hub: `gompeifieldd` as a service, the `gompeifield` CLI, WPILib and OpenSSL libraries, the first-party tools, the Python tool runtime | `gompeifield-hub_<version>_amd64.deb` | `gompeifield-hub-<version>-win64.msi` |
| Dashboard: the Flutter app, for field laptops | `gompeifield-dashboard_<version>_amd64.deb` | `gompeifield-dashboard-<version>-win64.msi` |

The hub and the dashboard are separate so a laptop can take the dashboard without a hub service. The packaged tool is the C++ `hello-field`. The Python one ships as a bundle, `hello-field-<version>-python.gftool`, to try `gompeifield tool install` with: it takes over from the C++ one until it's removed.

## What the hub package sets up

| | Linux | Windows |
|---|---|---|
| Service | systemd unit `gompeifieldd` (`Type=notify`, user `gompeifield`, restarts on failure; stopping it stops every tool) | Windows service `gompeifieldd` ("GompeiField hub"), automatic, LocalSystem, restarts on failure |
| Programs | `/usr/bin/gompeifieldd`, `/usr/bin/gompeifield` | `C:\Program Files\GompeiField\bin\` (added to the system `PATH`) |
| Settings | `/etc/gompeifield/gompeifieldd.toml` (a conffile: kept on upgrade) | `C:\Program Files\GompeiField\etc\gompeifieldd.toml` |
| Packaged tools | `/usr/lib/gompeifield/tools/` | `C:\Program Files\GompeiField\tools\` |
| Your own tools | `gompeifield tool install` (kept in `/var/lib/gompeifield/bundles/`), or a folder in `/var/lib/gompeifield/local-tools/` | `gompeifield tool install` (kept in `%ProgramData%\GompeiField\bundles\`), or a folder in `%ProgramData%\GompeiField\local-tools\` |
| Python tool runtime (`run.runtime = "python"`) | Ubuntu's `python3` (a dependency) with the SDK, pyntcore and websockets in `/usr/lib/gompeifield/python/` | `C:\Program Files\GompeiField\python\` (python.org's embeddable build, packages in `Lib\site-packages\`) |
| Example bundles | `/usr/lib/gompeifield/bundles/` | `C:\Program Files\GompeiField\bundles\` |
| Data (configs, logs, recordings, certificate, password) | `/var/lib/gompeifield/` (removed on `apt purge`) | `%ProgramData%\GompeiField\` (kept on uninstall); the hub's own log is `hub.log` there |
| Logs | `journalctl -u gompeifieldd` | `%ProgramData%\GompeiField\hub.log` |
| Firewall | nothing (Ubuntu has no firewall on by default) | a Windows Firewall rule for `gompeifieldd.exe` |

After installing, set the field password (needed for any change from the dashboard or CLI):

```bash
sudo gompeifieldd set-password
```

On Windows, from an administrator prompt: `gompeifieldd set-password`. Both read the installed config to find the data dir.

To add your own tool, install its bundle: `gompeifield tool install my-tool-1.0.0.gftool` (or Install tool in the dashboard). A tool's directory copied into the local tools dir works too, after a service restart. See [Bundles](../docs/TOOL-SDK.md#bundles).

## The `gompeifield` CLI

On the hub machine it needs no flags: it reads the installed config for the port and trusts the hub's own certificate.

```bash
gompeifield status
gompeifield tool list
gompeifield tool restart hello-field     # asks for the field password
gompeifield field get > field.json
gompeifield field set field.json
gompeifield tool install /usr/lib/gompeifield/bundles/hello-field-0.1.0-python.gftool
gompeifield tool rollback hello-field    # or: gompeifield tool remove hello-field
gompeifield tool pack my-tool/           # makes my-tool-<version>.gftool (no hub needed)
```

From another machine: `gompeifield --hub 10.1.90.2 --fingerprint AB:CD:… status`, with the fingerprint from `gompeifieldd tls-fingerprint` on the hub. For changes, the password comes from `GOMPEIFIELD_PASSWORD`, `--password-stdin`, or a prompt.

## Building

**Linux**, in a clean Ubuntu 26.04 container (like CI), with Docker:

```bash
scripts/package-linux.sh out/                 # both .debs (downloads Flutter in the container)
scripts/package-linux.sh out/ --no-dashboard  # the hub only
```

Or directly on Ubuntu 26.04, after `sudo scripts/setup-ubuntu.sh --dashboard --package`, `scripts/setup-python.sh` and installing Flutter:

```bash
cmake --preset linux-package && cmake --build --preset linux-package && cpack --preset linux-package
```

**Windows**, from a Developer PowerShell, after `.\scripts\setup-windows.ps1 -Package` (installs WiX, versions.json `tools.wix`), `.\scripts\setup-python.ps1` and installing Flutter:

```powershell
cmake --preset windows-msvc-package; cmake --build --preset windows-msvc-package
cpack --preset windows-hub; cpack --preset windows-dashboard
```

Both need the Python SDK environment (`.venv/`): it builds the Python `hello-field` bundle and, at install time ([`python-runtime.cmake`](python-runtime.cmake)), fetches the Python tool runtime's wheels for the target Python (`versions.json` `hub_python`: 3.14, Ubuntu 26.04's). On Windows it also downloads python.org's embeddable build, checked against the pinned SHA-256, and removes its `._pth` file so Python honours the `PYTHONPATH` the hub sets.

## Smoke tests

Each installs the packages on a clean machine, checks the service, the CLI and the dashboard, then removes everything. CI runs both (`package-linux`/`smoke-linux` and `package-windows`/`smoke-windows`).

| Script | Where it runs |
|---|---|
| [`tests/smoke-deb-docker.sh`](tests/smoke-deb-docker.sh) `<hub.deb> [<dashboard.deb>]` | Any Linux machine with Docker: starts a throwaway Ubuntu 26.04 container with systemd as PID 1 and runs `smoke-deb.sh` in it |
| [`tests/smoke-deb.sh`](tests/smoke-deb.sh) | As root, on a clean Ubuntu 26.04 machine with systemd. It installs packages, so not on a machine you care about |
| [`tests/smoke-msi.ps1`](tests/smoke-msi.ps1) `-HubMsi … [-DashboardMsi …]` | An administrator PowerShell on a clean Windows machine (a CI runner or a VM) |

They check:
- the service is enabled and running, and `hello-field` runs
- the CLI works, as root and as an ordinary user, by fingerprint too
- `set-password`, a wrong password, and `stop`/`start`/`restart`
- killing the hub's process leaves no tool behind, and the service manager restarts it
- a clean stop stops the tools
- a reinstall keeps the data and an edited config (Linux)
- the dashboard has every library it needs and starts
- removal leaves no programs, service or processes behind
