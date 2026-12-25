# gompeifield (Python SDK)

The tool side of the GompeiField hub contract. See `docs/TOOL-SDK.md` in the
repository for the contract and `tools/hello-field/python/hello_field.py` for
a complete tool.

```python
import sys
from gompeifield import Tool, ActionResult
from gompeifield.geometry import Pose2d

tool = Tool.from_env()
counter = tool.nt.publish_int("counter")

@tool.action("reset-counter")
def reset(params):
    return ActionResult.success("reset")

sys.exit(tool.run())
```

`gompeifield.testing.FakeHub` runs a tool without a real hub, for tests.
