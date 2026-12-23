#!/usr/bin/env python3
"""canon-relay: serve Canon live view (gphoto2) as MJPEG over HTTP.

gphoto2 runs continuously and is never touched when viewers come and go.
Each viewer is always sent the NEWEST frame: while a slow client is still
receiving one frame, any frames that arrive in the meantime are dropped
instead of queued, so lag can't build up on a weak Wi-Fi link.
Any number of viewers can connect at once.

Endpoints:
  /feed      multipart MJPEG stream (path configurable with FEED_PATH)
  /snapshot  single newest JPEG
  /status    plain-text camera / client / fps info

Settings (environment variables):
  PORT=8080  FEED_PATH=feed  RETRY_MIN=2  RETRY_MAX=5
  STALL_TIMEOUT=8   restart gphoto2 if no complete frame for this many seconds
  SNDBUF=262144     per-client socket send buffer in bytes (0 = kernel default)

Standard library only. Needs Python 3.7+.
"""

import asyncio
import os
import re
import signal
import socket
import sys
import time
from collections import deque

PORT = int(os.environ.get("PORT", "8080"))
FEED_PATH = "/" + os.environ.get("FEED_PATH", "feed").strip("/")
RETRY_MIN = float(os.environ.get("RETRY_MIN", "2"))
RETRY_MAX = float(os.environ.get("RETRY_MAX", "5"))
STALL_TIMEOUT = float(os.environ.get("STALL_TIMEOUT", "8"))
SNDBUF = int(os.environ.get("SNDBUF", "262144"))

BOUNDARY = "frame"
PART_HEAD = ("--%s\r\nContent-Type: image/jpeg\r\nContent-Length: " % BOUNDARY).encode()
MAX_FRAME = 4 * 1024 * 1024
FRESH_SECONDS = 2.0  # a frame older than this is not sent to a new viewer


def log(msg):
    print("canon-relay: %s" % msg, file=sys.stderr, flush=True)


# --------------------------------------------------------------------------
# JPEG frame splitting
# --------------------------------------------------------------------------

# After a scan's header, entropy-coded data runs until a real marker:
# FF followed by something other than 00 (stuffing), D0-D7 (restart) or FF (fill)
_ENTROPY_END = re.compile(rb"\xff[\x01-\xcf\xd8-\xfe]")


def jpeg_end(buf, start):
    """Index just past the EOI of the JPEG whose SOI is at buf[start].

    Returns -1 if more data is needed, -2 if the data is not valid JPEG.
    Walks the marker segments, so an embedded EXIF thumbnail (which has its
    own SOI/EOI) can't be mistaken for the end of the frame.
    """
    n = len(buf)
    pos = start + 2
    while True:
        if pos + 2 > n:
            return -1
        if buf[pos] != 0xFF:
            return -2
        marker = buf[pos + 1]
        if marker == 0xFF:  # fill byte
            pos += 1
            continue
        if marker == 0xD9:  # EOI
            return pos + 2
        if marker == 0x00:
            return -2
        if marker == 0x01 or 0xD0 <= marker <= 0xD8:  # no length field
            pos += 2
            continue
        if pos + 4 > n:
            return -1
        length = (buf[pos + 2] << 8) | buf[pos + 3]
        if length < 2:
            return -2
        pos += 2 + length
        if marker == 0xDA:  # SOS: entropy-coded data follows
            m = _ENTROPY_END.search(buf, pos)
            if m is None:
                return -1
            pos = m.start()


def extract_frames(buf):
    """Remove every complete JPEG from the bytearray buf and return them."""
    frames = []
    while True:
        s = buf.find(b"\xff\xd8\xff")
        if s < 0:
            del buf[: max(0, len(buf) - 2)]
            return frames
        if s > 0:
            del buf[:s]
        end = jpeg_end(buf, 0)
        if end == -1:
            if len(buf) > MAX_FRAME:
                buf.clear()
            return frames
        if end == -2:
            del buf[:2]  # not a real frame start, resync on the next SOI
            continue
        frames.append(bytes(buf[:end]))
        del buf[:end]


# --------------------------------------------------------------------------
# Shared state
# --------------------------------------------------------------------------

class FrameSource:
    def __init__(self):
        self.frame = None
        self.frame_time = 0.0
        self.total = 0
        self.times = deque(maxlen=200)
        self.waiters = set()  # one asyncio.Event per connected viewer
        self.camera = "starting"

    def publish(self, jpeg):
        now = time.monotonic()
        self.frame = jpeg
        self.frame_time = now
        self.total += 1
        self.times.append(now)
        for ev in self.waiters:
            ev.set()

    def fps(self):
        now = time.monotonic()
        return sum(1 for t in self.times if now - t <= 5.0) / 5.0

    def fresh_frame(self, max_age):
        if self.frame is not None and time.monotonic() - self.frame_time < max_age:
            return self.frame
        return None


# --------------------------------------------------------------------------
# Camera supervision
# --------------------------------------------------------------------------

async def run_quiet(*argv):
    """Run a helper command with a 5s limit, ignoring output and failures."""
    p = None
    try:
        p = await asyncio.create_subprocess_exec(
            *argv,
            stdin=asyncio.subprocess.DEVNULL,
            stdout=asyncio.subprocess.DEVNULL,
            stderr=asyncio.subprocess.DEVNULL,
        )
        await asyncio.wait_for(p.wait(), 5)
    except asyncio.TimeoutError:
        try:
            p.kill()
        except ProcessLookupError:
            pass
    except OSError:
        pass


async def stop_process(proc):
    """SIGTERM, 3s grace, then SIGKILL. True if it had to be killed."""
    if proc.returncode is not None:
        return False
    try:
        proc.terminate()
    except ProcessLookupError:
        return False
    try:
        await asyncio.wait_for(proc.wait(), 3)
        return False
    except asyncio.TimeoutError:
        log("gphoto2 ignored SIGTERM, sending SIGKILL")
        try:
            proc.kill()
        except ProcessLookupError:
            pass
        try:
            await asyncio.wait_for(proc.wait(), 5)
        except asyncio.TimeoutError:
            log("gphoto2 still not gone after SIGKILL")
        return True


async def run_gphoto(src):
    """Run one gphoto2 live view session. Returns True if it was force-killed."""
    proc = await asyncio.create_subprocess_exec(
        "gphoto2", "--quiet", "--stdout", "--capture-movie",
        stdin=asyncio.subprocess.DEVNULL,
        stdout=asyncio.subprocess.PIPE,
    )
    buf = bytearray()
    last_frame = time.monotonic()
    first = True
    try:
        while True:
            try:
                chunk = await asyncio.wait_for(proc.stdout.read(65536), STALL_TIMEOUT)
            except asyncio.TimeoutError:
                log("no data from camera for %gs, restarting gphoto2" % STALL_TIMEOUT)
                break
            if not chunk:
                break  # EOF: gphoto2 exited
            buf += chunk
            frames = extract_frames(buf)
            now = time.monotonic()
            if frames:
                last_frame = now
                src.publish(frames[-1])  # newest only
                if first:
                    first = False
                    src.camera = "streaming"
                    log("first frame received (%d bytes)" % len(frames[-1]))
            elif now - last_frame > STALL_TIMEOUT:
                log("no complete frame for %gs, restarting gphoto2" % STALL_TIMEOUT)
                break
    finally:
        killed = await stop_process(proc)
    return killed


async def camera_loop(src):
    delay = RETRY_MIN
    dirty = False
    while True:
        await run_quiet("pkill", "-x", "gphoto2")
        await run_quiet("pkill", "-f", "gvfs-gphoto2-volume-monitor")
        if dirty:
            log("resetting camera live view state")
            await run_quiet("gphoto2", "--quiet", "--set-config", "viewfinder=0")
            dirty = False

        log("starting gphoto2 live view")
        src.camera = "starting"
        started = time.monotonic()
        try:
            dirty = await run_gphoto(src)
        except OSError as e:
            log("cannot run gphoto2: %s" % e)
        except Exception as e:  # keep the supervisor alive whatever happens
            log("unexpected error: %r" % (e,))
        src.camera = "down"

        ran = time.monotonic() - started
        if ran >= 10:
            delay = RETRY_MIN
        else:
            delay = min(delay * 2, RETRY_MAX)
        log("gphoto2 stopped after %.0fs, restarting in %gs" % (ran, delay))
        await asyncio.sleep(delay)


# --------------------------------------------------------------------------
# HTTP server
# --------------------------------------------------------------------------

REASONS = {200: "OK", 404: "Not Found", 405: "Method Not Allowed",
           503: "Service Unavailable"}


async def respond(writer, code, body, ctype="text/plain", head_only=False):
    head = ("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
            "Connection: close\r\nCache-Control: no-store\r\n"
            "Access-Control-Allow-Origin: *\r\n\r\n"
            % (code, REASONS.get(code, ""), ctype, len(body)))
    writer.write(head.encode() + (b"" if head_only else body))
    await writer.drain()


async def serve_feed(reader, writer, src, peer, head_only):
    writer.write((
        "HTTP/1.1 200 OK\r\n"
        "Cache-Control: no-cache, no-store, must-revalidate\r\n"
        "Pragma: no-cache\r\n"
        "Access-Control-Allow-Origin: *\r\n"   # lets a web page (the Micro-wavetable rig) read the pictures
        "Connection: close\r\n"
        "Content-Type: multipart/x-mixed-replace;boundary=%s\r\n\r\n" % BOUNDARY
    ).encode())
    if head_only:
        await writer.drain()
        return

    sock = writer.get_extra_info("socket")
    if sock is not None:
        try:
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            if SNDBUF > 0:
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, SNDBUF)
        except OSError:
            pass
    # drain() then waits for each frame to be fully handed to the kernel
    writer.transport.set_write_buffer_limits(high=0, low=0)

    ev = asyncio.Event()
    src.waiters.add(ev)
    log("viewer %s connected (%d now)" % (peer, len(src.waiters)))
    sent = 0
    last_total = -1
    try:
        if src.fresh_frame(FRESH_SECONDS) is not None:
            ev.set()
        while True:
            try:
                await asyncio.wait_for(ev.wait(), 2.0)
            except asyncio.TimeoutError:
                if reader.at_eof() or writer.is_closing():
                    break
                continue
            ev.clear()
            if reader.at_eof() or writer.is_closing():
                break
            frame = src.frame
            if frame is None or src.total == last_total:
                continue
            last_total = src.total
            writer.write(b"".join(
                (PART_HEAD, b"%d\r\n\r\n" % len(frame), frame, b"\r\n")))
            await writer.drain()  # slow client: newer frames replace this one
            sent += 1
    finally:
        src.waiters.discard(ev)
        log("viewer %s left after %d frames (%d now)" % (peer, sent, len(src.waiters)))


async def handle(reader, writer, src):
    peer = writer.get_extra_info("peername")
    peer = peer[0] if peer else "?"
    try:
        try:
            head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 5)
        except (asyncio.TimeoutError, asyncio.IncompleteReadError,
                asyncio.LimitOverrunError):
            return
        parts = head.split(b"\r\n", 1)[0].decode("latin-1").split()
        if len(parts) < 2 or parts[0] not in ("GET", "HEAD"):
            await respond(writer, 405, b"Method Not Allowed\n")
            return
        head_only = parts[0] == "HEAD"
        path = parts[1].split("?", 1)[0]

        if path == FEED_PATH:
            await serve_feed(reader, writer, src, peer, head_only)
        elif path == "/snapshot":
            frame = src.fresh_frame(5.0)
            if frame is None:
                await respond(writer, 503, b"No recent frame from camera\n")
            else:
                await respond(writer, 200, frame, "image/jpeg", head_only)
        elif path in ("/", "/status"):
            age = time.monotonic() - src.frame_time if src.frame else -1
            body = ("camera: %s\nviewers: %d\nfps: %.1f\nframes: %d\n"
                    "last_frame_age_s: %.1f\n"
                    % (src.camera, len(src.waiters), src.fps(), src.total, age))
            await respond(writer, 200, body.encode(), head_only=head_only)
        else:
            await respond(writer, 404, b"Not Found\n")
    except OSError:
        pass  # client went away
    finally:
        try:
            writer.close()
        except Exception:
            pass


async def main():
    src = FrameSource()
    server = await asyncio.start_server(
        lambda r, w: handle(r, w, src), "0.0.0.0", PORT)
    log("serving http://0.0.0.0:%d%s (also /snapshot and /status)" % (PORT, FEED_PATH))
    cam = asyncio.ensure_future(camera_loop(src))

    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        loop.add_signal_handler(sig, stop.set)
    await stop.wait()

    log("stopping")
    server.close()
    cam.cancel()
    try:
        await cam
    except asyncio.CancelledError:
        pass
    log("stopped")


if __name__ == "__main__":
    asyncio.run(main())
