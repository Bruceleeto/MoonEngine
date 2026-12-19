#!/usr/bin/env python3
"""make viewer: the disc's tracks and cars beside what make assets made of them.

  serve.py <disc image> <gt4_dcmesh> <pc/dc> <cache folder> [port]

/data/dc/<crs|car>/<name> is the converted file, /data/road/crs/<name> a track's
driving line and road, /data/orig/<kind>/<name>
the original, unpacked from the disc by gt4_dcmesh --view when asked for and
kept in the cache folder (the last few). Only this computer can connect."""
import json, os, re, subprocess, sys, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import unquote, urlparse

DISC, TOOL, DC, CACHE = [os.path.abspath(a) for a in sys.argv[1:5]]
PORT = int(sys.argv[5]) if len(sys.argv) > 5 else 8766
HERE = os.path.dirname(os.path.abspath(__file__))
KEEP = 12
NAME = re.compile(r'^[A-Za-z0-9_+-]+$')
making = threading.Lock()


def original(kind, name):
    out = os.path.join(CACHE, f'{kind}_{name}.gtv')
    with making:
        if not os.path.exists(out) or os.path.getmtime(out) < os.path.getmtime(TOOL):
            tmp = out + '.tmp'
            r = subprocess.run([TOOL, DISC, '--view', 'car' if kind == 'car' else 'course', name, tmp],
                               capture_output=True, text=True)
            if r.returncode or not os.path.exists(tmp):
                raise RuntimeError(r.stderr[-400:] or 'gt4_dcmesh failed')
            os.replace(tmp, out)
        os.utime(out)
        kept = sorted((f for f in os.listdir(CACHE) if f.endswith('.gtv')),
                      key=lambda f: os.path.getmtime(os.path.join(CACHE, f)))
        for f in kept[:-KEEP]:
            os.remove(os.path.join(CACHE, f))
    return out


def listing():
    out = {}
    for kind in ('crs', 'car'):
        d = os.path.join(DC, kind)
        names = os.listdir(d) if os.path.isdir(d) else []
        # a car's other files: _z1, _z2 by night, _c<n> other paints
        out[kind] = sorted([n[:-4], os.path.getsize(os.path.join(d, n))] for n in names if n.endswith('.dcm')
                           and not (kind == 'car' and re.search(r'(_z\d)?(_c\d+)?\.dcm$', n).group() != '.dcm'))
    return out


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype='application/json'):
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-cache')
        self.end_headers()
        self.wfile.write(body)

    def file(self, path, ctype='application/octet-stream'):
        with open(path, 'rb') as f:
            self.send(200, f.read(), ctype)

    def do_GET(self):
        parts = unquote(urlparse(self.path).path).strip('/').split('/')
        try:
            if parts == ['']:
                return self.file(os.path.join(HERE, 'index.html'), 'text/html; charset=utf-8')
            if parts in (['viewer.js'], ['ideas.js'], ['top.js']):
                return self.file(os.path.join(HERE, parts[0]), 'text/javascript; charset=utf-8')
            if parts == ['list']:
                return self.send(200, json.dumps(listing()).encode())
            if len(parts) == 4 and parts[0] == 'data' and parts[2] in ('crs', 'car') and NAME.match(parts[3]):
                if parts[1] == 'dc':
                    return self.file(os.path.join(DC, parts[2], parts[3] + '.dcm'))
                if parts[1] == 'road' and parts[2] == 'crs':  # the course file without its models
                    return self.file(os.path.join(DC, 'crs', parts[3] + '.crs'))
                if parts[1] == 'orig':
                    return self.file(original(parts[2], parts[3]))
            self.send(404, b'"not here"')
        except FileNotFoundError:
            self.send(404, b'"no such file: run make assets"')
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as e:
            self.send(500, json.dumps(str(e)).encode())


os.makedirs(CACHE, exist_ok=True)
print(f'viewer: http://localhost:{PORT}/   (Ctrl+C stops it)', flush=True)
try:
    ThreadingHTTPServer(('127.0.0.1', PORT), Handler).serve_forever()
except KeyboardInterrupt:
    pass
