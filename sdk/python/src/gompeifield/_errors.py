EXIT_OK = 0
EXIT_FAILURE = 1
EXIT_CONFIG_ERROR = 78  # EX_CONFIG: the hub won't restart the tool until its config changes


class SdkError(Exception):
    """A mistake in how the tool uses the SDK or in its environment: a missing
    GOMPEIFIELD_* variable, a topic or action that isn't in the manifest, a
    manifest that doesn't parse. Raised before anything reaches the hub."""


class ConfigError(Exception):
    """Raise from an on_configure handler when the tool can't run with that
    config. The tool exits 78 and the hub waits for a config change."""
