# D5: Default auth is a field password for writes

**Status:** accepted, 2026-12-24

## Decision

Anyone on the field network can **view** the dashboard and read the API. **Changing** anything (config, starting and stopping tools, actions, installing tools) needs the field password, which is set at install. Tools authenticate with a token for each launch, passed in their environment.

## Why

- Practice fields have visitors, students and other teams on the network. Seeing status is useful to all of them, but changing the network or calibration shouldn't be one click away for everyone.
- One password is simple enough that people will actually use it.

## Not chosen

- **Open by default:** relies on the field network being isolated, which it often isn't (Field Radio deliberately puts people on it).
- **Password for everything:** safer, but it makes casual viewing (a status screen, a team's laptop) annoying for little gain.

## Consequences

- The API marks each operation as read or write, and write operations need a session from the password or a tool token. This is in [`api/openapi.yaml`](../../api/openapi.yaml).
- An install can switch reads to need the password too.
