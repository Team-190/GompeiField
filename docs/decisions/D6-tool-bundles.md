# D6: Tool bundles: one Python, installed bundles win, automatic rollback

**Status:** accepted, 2026-12-24

## Decision

A tool ships as a `.gftool` bundle: a zip with `gompeifield-tool.toml` at the top. The hub installs it over the control API (`POST /api/v1/tools`, the `gompeifield tool install` CLI command, or the dashboard), into `<data_dir>/bundles/<id>/`. Three choices shape how that works:

1. **The hub ships one Python.** A tool with `run.runtime = "python"` runs on a Python that comes with the hub package, with the Python SDK and its dependencies (pyntcore, websockets) already on its path. On Ubuntu that's the distribution's `python3`, with the packages under `/usr/lib/gompeifield/python`. On Windows it's python.org's embeddable build in the install dir. A bundle carries only its own code, plus anything extra it needs in `lib/`.
2. **An installed bundle wins.** If a bundle and a tools dir both have a tool with the same id, the hub runs the bundle. Removing the bundle brings the tools-dir copy back. So a team can upgrade a packaged first-party tool without waiting for a new hub package, and undo that by removing the bundle.
3. **Rollback is automatic, and manual too.** After an upgrade the new version is on probation (30 s by default, `--probation-ms`). If it crashes, exits with code 78, or never registers before then, the hub goes back to the previous version on its own. An operator can also roll back with `gompeifield tool rollback <id>` or the dashboard's Roll back button. The hub keeps the current and the previous version of each bundle; a second rollback goes forward again.

## Why

- **One Python:** a bundle stays small and platform-neutral (one `.gftool` for Linux and Windows), and authors don't have to solve Python packaging on Windows. The SDK and pyntcore versions match the hub, because they come from the same package.
- **Bundle wins:** the alternatives either block upgrades of packaged tools (tools dir wins) or force a choice at install time that most operators can't make. With "bundle wins" the result is always the most recently installed version, and removal is a clean undo.
- **Automatic rollback:** an upgrade done minutes before a practice match must not leave the field without the tool. Most bad upgrades fail at once (a missing dependency, a config the new version rejects, a crash on start), and probation catches exactly those.

## Not chosen

- **Each bundle brings its own Python** (a virtualenv or an embedded interpreter in every bundle): bundles of 30–100 MB, one per platform, and a separate copy of pyntcore for every tool.
- **Tools dir wins, or a refused install:** no way to upgrade a packaged tool from the field.
- **Manual rollback only:** relies on someone noticing in time.
- **Keeping every version:** more disk, and more to explain, for little gain. Two is enough to undo one upgrade.

## Consequences

- `run.runtime` (`native` or `python`) is in the manifest schema. Python tools list the same script as the entrypoint for every platform.
- The hub package depends on `python3` at the minor version its packaged wheels are built for (`versions.json` `hub_python`), and installing it downloads those wheels at build time.
- An upgrade whose config schema rejects the stored config starts from the new version's defaults. The old config is kept as `config.json.invalid` and comes back on a rollback, if the earlier version accepts it.
- Bundles are not signed yet. Installing one needs the field password (D5); signing is in [Stage 4](../stages/STAGE-4-ecosystem.md).
