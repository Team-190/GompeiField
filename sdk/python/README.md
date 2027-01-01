# gompeifield (Python SDK)

The tool side of the GompeiField hub contract. See
`tools/hellofield/python/hellofield.py` in the repository for a complete tool.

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
