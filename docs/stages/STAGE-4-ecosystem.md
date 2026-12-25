# Stage 4: ecosystem

> **Status:** not started. Needs Stages 0–3.

## Goal

Make it easy for other teams to install GompeiField, and for anyone to write and share a tool.

## Deliverables

- `.gftool` bundle signing (optional). Install, upgrade, rollback and removal from the CLI and the dashboard are done (Stage 0, [D6](../decisions/D6-tool-bundles.md))
- A tool author guide: tutorial from an empty folder to a published bundle, built on `hello-field`
- A project template (`gompeifield tool new <id> --lang cpp|python`)
- A list of community tools (a simple index file, no store service)
- Release process: versioned releases, changelog, `.deb` apt repo, signed MSI
- New first-party tool candidates (each with its own design doc before any code):
  - **Field timer / practice match control:** match phases on NT4, so tools and robot logs can tag data by match phase
  - **Driver Station status board:** every team's connection state and battery on one screen (needs a read-only data source; design TBD)
  - **Tag map survey:** use Ground Truth's cameras to measure a custom field's AprilTag positions and export a WPILib `AprilTagFieldLayout`

## Exit criteria

- [ ] A team outside 190 installs GompeiField and runs Field Radio from the docs alone.
- [ ] Someone outside the core developers writes, packages and installs a tool using only the tool author guide.
- [ ] At least one new first-party tool goes from design doc to release, following the same stage pattern.
