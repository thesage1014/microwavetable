#!/usr/bin/env python3
"""A pretend camera: serves a video file, looped, as an MJPEG stream, so the rig can be tried without hardware.

    python3 fake_mjpeg.py sample/bunny_laser.mp4          then connect the rig to  http://localhost:8081/stream
    python3 fake_mjpeg.py video.mp4 --port 8082 --no-cors  (behaves like a camera server without CORS headers)

Needs ffmpeg on the PATH."""
import argparse, http.server, shutil, socketserver, subprocess, sys


def make_handler(video, fps, cors):
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args): sys.stderr.write('%s\n' % (fmt % args))

        def do_GET(self):
            if not self.path.startswith('/stream'):
                self.send_error(404, 'Try /stream'); return
            cmd = ['ffmpeg', '-v', 'error', '-re', '-stream_loop', '-1', '-i', video, '-vf', 'fps=%g,scale=640:-2' % fps,
                   '-q:v', '5', '-f', 'mpjpeg', '-boundary_tag', 'frame', '-']
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE)
            self.send_response(200)
            self.send_header('Content-Type', 'multipart/x-mixed-replace;boundary=frame')
            self.send_header('Cache-Control', 'no-store')
            if cors: self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
            try:
                while True:
                    chunk = proc.stdout.read(8192)
                    if not chunk: break
                    self.wfile.write(chunk)
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                proc.kill()
    return H


class S(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('video'); p.add_argument('--port', type=int, default=8081); p.add_argument('--fps', type=float, default=30)
    p.add_argument('--no-cors', action='store_true', help='do not send CORS headers, like many real camera servers')
    a = p.parse_args()
    if not shutil.which('ffmpeg'): sys.exit('ffmpeg is needed on the PATH')
    print('MJPEG stream: http://localhost:%d/stream   (Ctrl+C to stop)' % a.port)
    try: S(('0.0.0.0', a.port), make_handler(a.video, a.fps, not a.no_cors)).serve_forever()
    except KeyboardInterrupt: print()


if __name__ == '__main__':
    main()
