#!/usr/bin/env python3
"""Synthesize a laser-line-scanner video from an STL file.

Simulated rig
-------------
* The object sits on a turntable whose axis is the world Z axis.
* A flat-beam laser (vertical plane containing the turntable axis) lights a
  line on the side of the object that faces it.
* A camera, offset from the laser plane by a "triangulation angle", watches
  that line. Surface points nearer the laser shift sideways in the image, so
  the line's shape encodes the object's profile at the current angle.
* Output is a 640x480 video of a green line on black, with laser speckle,
  incidence-angle dimming, occlusion by the object itself, sensor noise and
  codec compression, roughly what a cheap webcam would give you.

Implementation note: instead of rotating the mesh each frame, the laser and
camera rig is rotated the opposite way around the (static) mesh. It is
equivalent and lets the ray-casting acceleration structure be built once.

Requires: numpy, opencv-python, trimesh, rtree
    pip install numpy opencv-python trimesh rtree
For .mp4 output, ffmpeg (if on PATH) encodes H.264 so the file plays in web browsers.
Without ffmpeg, OpenCV's mp4v codec is used, which browsers cannot play.

Optional but ~15x faster ray casting (trimesh picks it up automatically):
    pip install embreex
"""

import argparse
import math
import shutil
import subprocess
import sys
from pathlib import Path

import cv2
import numpy as np
import trimesh

OUT_W, OUT_H = 640, 480

HALO_SIGMA = 6.0        # px, wide faint glow around the line
HALO_GAIN = 0.07        # halo strength relative to the core
MIN_INTENSITY = 0.03    # lit points dimmer than this are invisible
SAMPLE_STEP_PX = 0.5    # spacing of splatted samples along the line
RAY_EPS = 1e-4          # normal offset for occlusion rays (mesh is unit-sized)
INCIDENCE_GAMMA = 0.6   # <1 keeps oblique surfaces visible, but dim


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------
def parse_args():
    p = argparse.ArgumentParser(
        description="Render a synthetic laser-line-scanner video of an STL on a turntable.",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    p.add_argument("stl", help="input STL file")
    p.add_argument("-o", "--output", default="laser_scan.mp4",
                   help="output video (.mp4 = H.264 via ffmpeg, plays in browsers; .avi = MJPG like a real webcam)")

    g = p.add_argument_group("object and turntable")
    g.add_argument("--up", choices=["x", "y", "z"], default="z",
                   help="which STL axis points up (the turntable axis)")
    g.add_argument("--center", choices=["bbox", "centroid", "none"], default="bbox",
                   help="where to put the object relative to the turntable axis; "
                        "'none' keeps the STL's own origin as the axis")
    g.add_argument("--revs", type=float, default=1.0, help="turntable revolutions in the video")
    g.add_argument("--seconds", type=float, default=10.0, help="video duration")
    g.add_argument("--fps", type=float, default=30.0, help="frames per second")

    g = p.add_argument_group("rig geometry (object is normalized so its largest dimension is 1)")
    g.add_argument("--triangulation-angle", type=float, default=35.0,
                   help="degrees between the laser plane and the camera's line of sight")
    g.add_argument("--camera-elevation", type=float, default=10.0,
                   help="degrees the camera looks down from horizontal")
    g.add_argument("--camera-distance", type=float, default=3.0,
                   help="camera distance, in object sizes (bigger = flatter perspective)")
    g.add_argument("--laser-distance", type=float, default=8.0,
                   help="laser source distance, in object sizes ('inf' = parallel sheet)")
    g.add_argument("--fill", type=float, default=0.85,
                   help="fraction of the frame the scan region may occupy")
    g.add_argument("--orientation", choices=["horizontal", "vertical"], default="horizontal",
                   help="'horizontal' mounts the camera on its side so the line runs left to "
                        "right across the 640 px axis (like the sketch); 'vertical' keeps the "
                        "line running top to bottom")

    g = p.add_argument_group("image look")
    g.add_argument("--line-sigma", type=float, default=2.4, help="gaussian sigma of the line, px")
    g.add_argument("--brightness", type=float, default=0.60, help="peak line brightness, 0-1")
    g.add_argument("--speckle", type=float, default=0.15, help="laser speckle strength, 0 = off")
    g.add_argument("--flicker", type=float, default=0.02, help="frame-to-frame brightness jitter")
    g.add_argument("--noise", type=float, default=0.010, help="sensor noise sigma, 0-1 scale")

    g = p.add_argument_group("simulation")
    g.add_argument("--rays", type=int, default=1500, help="laser rays per frame")
    g.add_argument("--gap-factor", type=float, default=12.0,
                   help="break the line where neighbouring hits are farther apart than this "
                        "many ray spacings (depth jumps, near-horizontal surfaces)")
    g.add_argument("--no-occlusion", action="store_true",
                   help="skip the camera line-of-sight test (faster, no self-shadowing)")
    g.add_argument("--seed", type=int, default=0)

    g = p.add_argument_group("output")
    g.add_argument("--codec", default=None, help="force OpenCV VideoWriter with this FOURCC (e.g. mp4v, MJPG); skips ffmpeg")
    g.add_argument("--png", default=None, help="also save the first frame to this PNG path")
    return p.parse_args()


# --------------------------------------------------------------------------
# Mesh
# --------------------------------------------------------------------------
def load_mesh(path, up, center):
    mesh = trimesh.load(path, force="mesh")
    if not isinstance(mesh, trimesh.Trimesh) or len(mesh.faces) == 0:
        sys.exit(f"Could not read a triangle mesh from {path}")
    mesh = mesh.copy()

    if up == "y":
        mesh.apply_transform(trimesh.transformations.rotation_matrix(math.pi / 2, [1, 0, 0]))
    elif up == "x":
        mesh.apply_transform(trimesh.transformations.rotation_matrix(-math.pi / 2, [0, 1, 0]))

    lo, hi = mesh.bounds
    if center == "bbox":
        cx, cy = (lo[:2] + hi[:2]) / 2
    elif center == "centroid":
        c = mesh.center_mass if mesh.is_watertight else mesh.centroid
        cx, cy = c[:2]
    else:
        cx = cy = 0.0
    mesh.apply_translation([-cx, -cy, -lo[2]])  # object always sits on the turntable (z = 0)

    # Normalize so the largest dimension (height or diameter) is 1.
    radius = float(np.max(np.hypot(mesh.vertices[:, 0], mesh.vertices[:, 1])))
    height = float(mesh.bounds[1][2])
    mesh.apply_scale(1.0 / max(height, 2 * radius))
    radius = float(np.max(np.hypot(mesh.vertices[:, 0], mesh.vertices[:, 1])))
    height = float(mesh.bounds[1][2])
    return mesh, radius, height


def check_ray_backend(mesh):
    try:
        mesh.ray.intersects_any(np.array([[5.0, 5.0, 5.0]]), np.array([[0.0, 0.0, 1.0]]))
    except ImportError as e:
        sys.exit(f"Ray casting needs the 'rtree' package: pip install rtree  ({e})")


# --------------------------------------------------------------------------
# Rig: laser plane + camera, both rigidly attached and rotating about Z
# --------------------------------------------------------------------------
class Rig:
    def __init__(self, radius, height, args, width, height_px):
        self.R, self.H = radius, height
        self.w, self.h = width, height_px
        self.cx, self.cy = (width - 1) / 2, (height_px - 1) / 2
        self.theta = math.radians(args.triangulation_angle)
        self.elev = math.radians(args.camera_elevation)
        self.cam_dist = args.camera_distance
        self.laser_dist = args.laser_distance

        # The visible line only lives on the laser-facing side of the axis, so aim the
        # camera at the middle of u in [u_lo, R] (u = distance along the laser direction).
        self.u_lo = -0.35 * radius
        self.u_mid = 0.5 * (self.u_lo + radius)
        self.z_mid = height / 2

        # Pick the focal length so the whole possible scan region fits the frame.
        cam = self.camera(0.0)
        corners = np.array([[u, 0.0, z] for u in (self.u_lo, radius) for z in (0.0, height)])
        rel = corners - cam["C"]
        depth = rel @ cam["fwd"]
        a = (rel @ cam["right"]) / depth
        b = (rel @ cam["up"]) / depth
        self.f = args.fill * min((width / 2) / np.abs(a).max(), (height_px / 2) / np.abs(b).max())

    def camera(self, alpha):
        u = np.array([math.cos(alpha), math.sin(alpha), 0.0])
        target = self.u_mid * u + np.array([0.0, 0.0, self.z_mid])
        az = alpha + self.theta
        d = np.array([math.cos(self.elev) * math.cos(az),
                      math.cos(self.elev) * math.sin(az),
                      math.sin(self.elev)])
        fwd = -d
        right = np.cross(fwd, [0.0, 0.0, 1.0])
        right /= np.linalg.norm(right)
        up = np.cross(right, fwd)
        return {"C": target + self.cam_dist * d, "fwd": fwd, "right": right, "up": up}

    def laser_rays(self, alpha, n):
        u = np.array([math.cos(alpha), math.sin(alpha), 0.0])
        z = np.linspace(0.0, self.H, n)
        axis_pts = np.column_stack([np.zeros(n), np.zeros(n), z])
        if math.isinf(self.laser_dist):
            origins = 5.0 * u[None, :] + axis_pts
            dirs = np.tile(-u, (n, 1))
        else:
            src = self.laser_dist * u + np.array([0.0, 0.0, self.H / 2])
            dirs = axis_pts - src
            dirs /= np.linalg.norm(dirs, axis=1, keepdims=True)
            origins = np.tile(src, (n, 1))
        return origins, dirs


# --------------------------------------------------------------------------
# Rendering
# --------------------------------------------------------------------------
def smooth_noise(rng, n):
    k = np.array([1, 2, 3, 2, 1], dtype=float)
    k /= k.sum()
    x = np.convolve(rng.standard_normal(n + 4), k, mode="valid")
    return x / math.sqrt((k ** 2).sum())  # unit variance


def splat(xs, ys, ws, w, h):
    """Bilinear-splat weighted points into a (h, w) float image."""
    x0 = np.floor(xs).astype(np.int64)
    y0 = np.floor(ys).astype(np.int64)
    fx, fy = xs - x0, ys - y0
    acc = np.zeros(w * h, dtype=np.float64)
    for dx, dy, wt in ((0, 0, (1 - fx) * (1 - fy)), (1, 0, fx * (1 - fy)),
                       (0, 1, (1 - fx) * fy), (1, 1, fx * fy)):
        xi, yi = x0 + dx, y0 + dy
        m = (xi >= 0) & (xi < w) & (yi >= 0) & (yi < h)
        acc += np.bincount(yi[m] * w + xi[m], weights=(ws * wt)[m], minlength=w * h)
    return acc.reshape(h, w).astype(np.float32)


def render_line(mesh, rig, alpha, args, rng):
    """Float image (h, w) of the laser line, values ~0..1, for rig angle alpha."""
    n = args.rays
    origins, dirs = rig.laser_rays(alpha, n)
    cam = rig.camera(alpha)

    locs, ridx, tidx = mesh.ray.intersects_location(origins, dirs, multiple_hits=False)
    if len(ridx) == 0:
        return np.zeros((rig.h, rig.w), np.float32)

    # Surface normal, flipped to face the laser; gives the incidence-angle falloff.
    d = dirs[ridx]
    nrm = mesh.face_normals[tidx].copy()
    nrm[np.einsum("ij,ij->i", nrm, d) > 0] *= -1
    cos_inc = np.clip(-np.einsum("ij,ij->i", nrm, d), 0.0, 1.0)

    ok = np.ones(len(ridx), dtype=bool)
    if not args.no_occlusion:
        to_cam = cam["C"] - locs
        to_cam /= np.linalg.norm(to_cam, axis=1, keepdims=True)
        facing = np.einsum("ij,ij->i", nrm, to_cam) > 0
        blocked = mesh.ray.intersects_any(locs + RAY_EPS * nrm, to_cam)
        ok = facing & ~blocked

    inten = np.zeros(n)
    pts = np.full((n, 3), np.nan)
    valid = np.zeros(n, dtype=bool)
    pts[ridx] = locs
    inten[ridx] = cos_inc ** INCIDENCE_GAMMA
    if args.speckle > 0:
        inten *= np.clip(1.0 + args.speckle * smooth_noise(rng, n), 0.0, 2.0)
    inten *= 1.0 + args.flicker * rng.standard_normal()
    valid[ridx] = ok & (inten[ridx] > MIN_INTENSITY)

    # Project lit points through the pinhole camera.
    px = np.full(n, np.nan)
    py = np.full(n, np.nan)
    rel = pts[valid] - cam["C"]
    depth = rel @ cam["fwd"]
    px[valid] = rig.cx + rig.f * (rel @ cam["right"]) / depth
    py[valid] = rig.cy - rig.f * (rel @ cam["up"]) / depth

    # Join neighbouring rays into line segments unless there is a depth jump or a hole.
    spacing = rig.H / (n - 1)
    with np.errstate(invalid="ignore"):
        gap = np.linalg.norm(pts[1:] - pts[:-1], axis=1)
        link = valid[:-1] & valid[1:] & (gap < args.gap_factor * spacing)
    s = np.nonzero(link)[0]
    if len(s) == 0:
        return np.zeros((rig.h, rig.w), np.float32)

    x0, y0, x1, y1 = px[s], py[s], px[s + 1], py[s + 1]
    seglen = np.hypot(x1 - x0, y1 - y0)
    cnt = np.maximum(1, np.ceil(seglen / SAMPLE_STEP_PX)).astype(np.int64)
    seg = np.repeat(np.arange(len(s)), cnt)
    first = np.cumsum(cnt) - cnt
    t = (np.arange(cnt.sum()) - first[seg] + 0.5) / cnt[seg]
    xs = x0[seg] + t * (x1 - x0)[seg]
    ys = y0[seg] + t * (y1 - y0)[seg]
    ii = inten[s][seg] + t * (inten[s + 1] - inten[s])[seg]
    ws = ii * (seglen / cnt)[seg]  # brightness per px of path length stays constant

    acc = splat(xs, ys, ws, rig.w, rig.h)
    sc = args.line_sigma
    core = cv2.GaussianBlur(acc, (0, 0), sc) * (sc * math.sqrt(2 * math.pi))
    halo = cv2.GaussianBlur(acc, (0, 0), HALO_SIGMA) * (HALO_SIGMA * math.sqrt(2 * math.pi))
    return args.brightness * (core + HALO_GAIN * halo)


def to_frame(line, args, rng):
    """Float line image -> noisy 8-bit BGR frame."""
    g = np.clip(line, 0, 1)
    img = np.dstack([0.05 * g, g, 0.03 * g])  # BGR: mostly green
    if args.noise > 0:
        img = img + rng.normal(0.0, args.noise, img.shape).astype(np.float32)
    return np.clip(img * 255.0 + 0.5, 0, 255).astype(np.uint8)


# --------------------------------------------------------------------------
# Video output
# --------------------------------------------------------------------------
class FrameSink:
    """Writes BGR frames. .mp4 goes through ffmpeg as H.264 (plays in browsers);
    otherwise falls back to OpenCV's VideoWriter."""

    def __init__(self, path, fps, codec):
        self.proc = None
        self.writer = None
        ext = Path(path).suffix.lower()
        ffmpeg = shutil.which("ffmpeg")
        if ffmpeg and ext in (".mp4", ".mov", ".mkv", ".webm") and codec is None:
            vcodec = ["-c:v", "libvpx-vp9", "-crf", "30", "-b:v", "0"] if ext == ".webm" else \
                     ["-c:v", "libx264", "-crf", "16", "-preset", "veryfast", "-movflags", "+faststart"]
            cmd = [ffmpeg, "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "bgr24",
                   "-s", f"{OUT_W}x{OUT_H}", "-r", f"{fps:g}", "-i", "-",
                   *vcodec, "-pix_fmt", "yuv420p", path]
            self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
            return
        fourcc = codec or ("MJPG" if ext == ".avi" else "mp4v")
        if ext in (".mp4", ".mov") and fourcc.lower() in ("mp4v", "xvid", "mjpg"):
            print("warning: ffmpeg not found, so this file uses a codec that web browsers "
                  "cannot play. Install ffmpeg, or re-encode: "
                  "ffmpeg -i in.mp4 -c:v libx264 -pix_fmt yuv420p out.mp4", file=sys.stderr)
        self.writer = cv2.VideoWriter(path, cv2.VideoWriter_fourcc(*fourcc), fps, (OUT_W, OUT_H))
        if not self.writer.isOpened():
            sys.exit(f"Could not open video writer for {path} with codec {fourcc}")

    def write(self, frame):
        if self.proc:
            self.proc.stdin.write(np.ascontiguousarray(frame).tobytes())
        else:
            self.writer.write(frame)

    def close(self):
        if self.proc:
            self.proc.stdin.close()
            if self.proc.wait() != 0:
                sys.exit("ffmpeg failed to encode the video")
        else:
            self.writer.release()


# --------------------------------------------------------------------------
# Main
# --------------------------------------------------------------------------
def main():
    args = parse_args()
    if args.laser_distance < 1.5:
        sys.exit("--laser-distance must be at least 1.5 object sizes")
    if args.camera_distance < 1.5:
        sys.exit("--camera-distance must be at least 1.5 object sizes")

    mesh, radius, height = load_mesh(args.stl, args.up, args.center)
    check_ray_backend(mesh)

    horizontal = args.orientation == "horizontal"
    # In horizontal mode the camera is on its side: render 480x640 then rotate to 640x480.
    rw, rh = (OUT_H, OUT_W) if horizontal else (OUT_W, OUT_H)
    rig = Rig(radius, height, args, rw, rh)

    n_frames = max(1, int(round(args.seconds * args.fps)))
    sink = FrameSink(args.output, args.fps, args.codec)

    rng = np.random.default_rng(args.seed)
    print(f"{n_frames} frames, {args.revs:g} rev, object radius {radius:.3f} height {height:.3f}",
          file=sys.stderr)

    for i in range(n_frames):
        # Turntable turns the object by +phi, i.e. the rig sees it at -phi.
        alpha = -2 * math.pi * args.revs * i / n_frames
        line = render_line(mesh, rig, alpha, args, rng)
        frame = to_frame(line, args, rng)
        if horizontal:
            frame = cv2.rotate(frame, cv2.ROTATE_90_CLOCKWISE)
        if i == 0 and args.png:
            cv2.imwrite(args.png, frame)
        sink.write(frame)
        if i % 10 == 0 or i == n_frames - 1:
            print(f"\r  frame {i + 1}/{n_frames}", end="", file=sys.stderr, flush=True)
    sink.close()
    print(f"\nwrote {args.output}", file=sys.stderr)


if __name__ == "__main__":
    main()
