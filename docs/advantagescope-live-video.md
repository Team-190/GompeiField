# AdvantageScope Live Video tab

> **Status:** design draft. This is meant to become an **upstream contribution** to [AdvantageScope](https://github.com/Mechanical-Advantage/AdvantageScope), so it stays generic: nothing in it depends on GompeiField. GompeiField is one source among others, alongside WPILib CameraServer, PhotonVision, Limelight and any camera that follows the spec.

## Why

AdvantageScope's live mode connects to an NT4 server and already shows live data in its 2D/3D field, line graph and other tabs. Video, though, is only available for **replaying** match video alongside a log. During practice the camera view sits in a separate browser window or dashboard, on a different clock from the data. A live video tab puts the camera next to the data, on the same timeline.

## What the tab does

- **Sources:** streams advertised over NT4 by the [spec below](#stream-advertisement-spec), WPILib CameraServer streams (`/CameraPublisher/<name>/streams`), and a URL typed in by hand.
- **Layout:** one or more feeds in a grid, each with its own source picker. Feeds and layout are saved with AdvantageScope's normal layout state.
- **Live and scrub:** live by default. When the user scrubs the timeline, the tab shows the buffered frame closest to that time, from a ring buffer of frames for each stream (size set by the user, e.g. 60 s). That works because every frame carries a capture timestamp on the NT4 server clock.
- **Overlays (optional, later):** when a stream advertises a calibration (camera matrix + pose, or a floor homography for top-down views), the tab can draw selected NT4 poses (`Pose2d`/`Pose3d`) on the video. That's how Ground Truth's stitched view gets robot outlines drawn by AdvantageScope itself.
- **Status:** each feed shows fps, latency (capture → display, using NT4 time sync), dropped frames, and which format it's using.

## Stream advertisement spec

A small, versioned convention that any NT4 publisher can follow. One topic per stream:

- **Topic:** `<any prefix>/streams/<name>`, e.g. `/GompeiField/ground-truth/streams/stitched`
- **Type:** `json`
- **Value:**

```json
{
  "spec": "nt-stream/1",
  "name": "stitched",
  "label": "Field (top-down)",
  "kind": "video",
  "clock": "nt4-server",
  "sources": [
    {
      "transport": "ws-h264",
      "url": "ws://10.1.90.250:5801/streams/stitched",
      "codec": "avc1.42E01F",
      "width": 1920, "height": 960, "fps": 30
    },
    {
      "transport": "mjpeg",
      "url": "http://10.1.90.250:5802/streams/stitched.mjpg",
      "width": 1280, "height": 640, "fps": 15
    }
  ],
  "calibration": {
    "type": "floor-homography",
    "field_to_image": [1, 0, 0, 0, 1, 0, 0, 0, 1]
  }
}
```

Rules:

- `sources` are listed in the publisher's order of preference. The client uses the first one it supports.
- `clock: "nt4-server"` means frame timestamps are microseconds on the NT4 server clock, the same clock as the server's topic timestamps. If there's no per-frame timestamp (e.g. plain MJPEG), the client uses arrival time and marks the feed as "approximate".
- `calibration` is optional. Types: `floor-homography` (3×3, field metres → pixels) and `pinhole` (intrinsics, distortion and the camera pose in field coordinates).
- Unknown fields are ignored, so the spec can grow without breaking clients.

### `ws-h264` transport

- WebSocket with binary messages.
- The first message is a JSON text message: `{ "codec": "avc1.42E01F", "description": "<base64 avcC>", "width": …, "height": … }`. That's all WebCodecs `VideoDecoder.configure()` needs.
- Every later message is one encoded frame: a 16-byte header (`magic "NTSV"`, `u8 version`, `u8 flags` (bit 0 = keyframe), `u16 reserved`, `u64 capture_timestamp_us`), then the AVCC frame.
- A client joining mid-stream gets a keyframe next. The server either forces one or holds the last keyframe group.
- No B-frames, so decode order is display order.

### `mjpeg` transport

The standard `multipart/x-mixed-replace` MJPEG that CameraServer serves. An optional `X-Timestamp-Us` header on each part carries the capture timestamp.

## Implementation notes (to confirm against AdvantageScope's current code)

- New tab type "Live Video", built like the existing tabs: a tab controller plus a renderer.
- Video decode happens in the renderer: WebCodecs `VideoDecoder` for `ws-h264`, an `<img>`/`ImageBitmap` path for MJPEG, drawn to a canvas so overlays work.
- Stream discovery reads `json` topics ending in `/streams/<name>`, plus CameraServer topics, from the live NT4 source that's already connected. It doesn't open a second NT connection.
- H.264 decoding depends on the Electron build including proprietary codecs, and on WebCodecs being available. Both need checking against AdvantageScope's pinned Electron version. If they aren't there, the tab uses MJPEG.
- **Alternative to discuss with the maintainers:** add live sources to the existing Video tab instead of making a new tab. Pick whichever they prefer.

## Path to upstream

1. **Open a discussion first.** Before writing code, open a GitHub issue or discussion on AdvantageScope describing the use case, the spec and the "new tab or extend Video tab" question, and ask whether a PR is welcome. AdvantageScope's maintainers decide what belongs in it, so their answer shapes everything after this.
2. **Prototype in our fork** (`Team-190/AdvantageScope`, branch `live-video`), with tests that match upstream conventions, and demo it against Ground Truth plus a plain CameraServer stream.
3. **Publish the spec** as its own small doc (in this repo now, wherever upstream prefers later), with a reference publisher and parser, so other vision projects can adopt it.
4. **Open the PR** in the shape the discussion agreed on, keeping it generic and small. Overlays come as a follow-up PR.

Until it's merged, GompeiField users can still view streams in the hub's dashboard, and AdvantageScope still shows Ground Truth's NT4 poses in the 2D/3D tabs, which need no changes.
