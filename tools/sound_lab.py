#!/usr/bin/env python3
"""Moon Engine Sound Lab — the panel (sounds/SOUND-LAB.md, slice S3).

One stdlib HTTP server, no dependencies. The page is a slider board; every Render
press calls the real binary's `--sound-bench` (offline, headless) and plays the WAV
back in the browser. Nothing here makes sound itself: the audio is MoonEngine's.

  python3 tools/sound_lab.py [--port 8097] [--host 127.0.0.1]

Env:
  MOON_BIN  MoonEngine binary   (default: ./build-linux/MoonEngine, or MoonEngine.exe on Windows)
  MOON_ISO  the disc image      (default: the usual GT4 path on this machine)
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def default_bin():
    if os.name == "nt":
        return os.path.join(ROOT, "MoonEngine.exe")
    return os.path.join(ROOT, "build-linux", "MoonEngine")


BIN = os.environ.get("MOON_BIN", default_bin())
ISO = os.environ.get("MOON_ISO", "/mnt/ssd/gt4/Gran Turismo 4 (USA) (v2.00).iso")

# The bench's part switches: the three rows the sound actually reads
# (race_audio.c: engine soundNum, MUFFLER +6 -> normal0..3, TURBINE +9 -> +4).
VARIANTS = [
    (0, "stock muffler"),
    (1, "sports muffler"),
    (2, "semi-racing muffler"),
    (3, "racing muffler"),
    (4, "turbo + stock muffler"),
    (5, "turbo + sports"),
    (6, "turbo + semi-racing"),
    (7, "turbo + racing"),
]

PAGE = """<!doctype html>
<html><head><meta charset="utf-8"><title>Moon Engine Sound Lab</title>
<style>
 body{background:#0d0f12;color:#e8e8ea;font:14px/1.5 system-ui,sans-serif;margin:0;padding:28px}
 h1{font-size:18px;letter-spacing:.12em;margin:0 0 18px;color:#ffcc40}
 .box{background:#14171c;border:1px solid #2a2f36;border-radius:10px;padding:16px;margin-bottom:14px;max-width:760px}
 label{display:block;margin:10px 0 4px;color:#9aa3ad;font-size:12px;letter-spacing:.08em;text-transform:uppercase}
 input[type=number],select{background:#0d0f12;color:#e8e8ea;border:1px solid #2a2f36;border-radius:6px;padding:6px 8px;width:140px}
 input[type=range]{width:100%}
 .row{display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end}
 button{background:#ffcc40;color:#111;border:0;border-radius:6px;padding:9px 18px;font-weight:700;cursor:pointer}
 button.ghost{background:#1d2229;color:#e8e8ea}
 button:disabled{opacity:.4}
 pre{background:#08090b;border:1px solid #222830;border-radius:8px;padding:10px;max-height:260px;overflow:auto;font-size:12px;color:#9fe0a8}
 audio{width:100%;margin-top:10px}
 .val{color:#ffcc40;font-variant-numeric:tabular-nums}
</style></head><body>
<h1>MOON ENGINE — SOUND LAB</h1>
<div class="box">
  <div class="row">
    <div><label>engine id</label><input id="id" type="number" value="21609"></div>
    <div><label>part variant</label><select id="variant"></select></div>
    <div><label>seconds</label><input id="secs" type="number" value="4" step="0.5" min="0.5" max="15"></div>
  </div>
  <label>rpm from <span class="val" id="r0v">1000</span> to <span class="val" id="r1v">7800</span></label>
  <input id="r0" type="range" min="600" max="9000" value="1000">
  <input id="r1" type="range" min="600" max="9000" value="7800">
  <div class="row" style="margin-top:12px">
    <div><label>mode</label><select id="mode">
      <option value="">sweep (rpm ramp)</option>
      <option value="auto">auto gears (GT4 ~ shift at 7300)</option>
      <option value="shift=1.2,2.6,4.0,5.6">manual: 4 button presses</option>
    </select></div>
    <button id="go">RENDER</button>
    <button class="ghost" id="banks">BANK REPORT</button>
  </div>
  <audio id="player" controls></audio>
  <pre id="out">ready. The bench renders offline through the engine's own ENGN control + SPU voices.</pre>
</div>
<script>
const V = %V;
const sel = document.getElementById('variant');
for (const [v,n] of V) { const o=document.createElement('option'); o.value=v; o.textContent=v+' — '+n; sel.appendChild(o); }
sel.value = 4;
const r0=document.getElementById('r0'), r1=document.getElementById('r1');
const sync=()=>{document.getElementById('r0v').textContent=r0.value;document.getElementById('r1v').textContent=r1.value};
r0.oninput=r1.oninput=sync;
document.getElementById('go').onclick=async()=>{
  const b=document.getElementById('out'); b.textContent='rendering...';
  const body={id:+document.getElementById('id').value, variant:+sel.value,
    rpm0:+r0.value, rpm1:+r1.value, secs:+document.getElementById('secs').value,
    mode:document.getElementById('mode').value};
  const r=await fetch('/api/render',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  const j=await r.json();
  b.textContent = j.ok ? j.log : ('FAILED: '+j.log);
  if(j.ok){ const p=document.getElementById('player'); p.src='/api/last.wav?t='+Date.now(); p.play(); }
};
document.getElementById('banks').onclick=async()=>{
  const b=document.getElementById('out'); b.textContent='reading banks...';
  const id=+document.getElementById('id').value;
  const r=await fetch('/api/banks?id='+id); b.textContent=await r.text();
};
</script></body></html>
"""


class Handler(BaseHTTPRequestHandler):
    last_wav = None
    lock = __import__("threading").Lock()

    def log_message(self, *a):  # quiet
        pass

    def _send(self, code, body, ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            page = PAGE.replace("%V", json.dumps(VARIANTS))
            return self._send(200, page.encode(), "text/html; charset=utf-8")
        if self.path.startswith("/api/last.wav"):
            with Handler.lock:
                data = Handler.last_wav
            if not data:
                return self._send(404, b"no render yet", "text/plain")
            return self._send(200, data, "audio/wav")
        if self.path.startswith("/api/banks"):
            qid = "21609"
            for kv in self.path.split("?", 1)[-1].split("&"):
                if kv.startswith("id="):
                    qid = kv.split("=", 1)[1]
            try:
                p = subprocess.run([BIN, ISO, "--sound-banks", qid, "--no-config"],
                                   capture_output=True, text=True, timeout=90)
                text = (p.stdout or "") + (p.stderr or "")
            except Exception as exc:  # noqa: BLE001
                text = f"failed: {exc}"
            return self._send(200, text.encode(), "text/plain; charset=utf-8")
        return self._send(404, b"not found", "text/plain")

    def do_POST(self):
        if not self.path.startswith("/api/render"):
            return self._send(404, b"not found", "text/plain")
        try:
            n = int(self.headers.get("Content-Length", "0"))
            req = json.loads(self.rfile.read(n) or b"{}")
        except Exception as exc:  # noqa: BLE001
            return self._send(200, json.dumps({"ok": False, "log": f"bad request: {exc}"}).encode())
        eid = int(req.get("id", 21609))
        variant = int(req.get("variant", 0))
        rpm0 = int(req.get("rpm0", 1000))
        rpm1 = int(req.get("rpm1", 7800))
        secs = float(req.get("secs", 4))
        mode = str(req.get("mode", "") or "")
        with tempfile.TemporaryDirectory(prefix="moon-soundlab-") as td:
            wav = os.path.join(td, "bench.wav")
            args = [BIN, ISO, "--sound-bench", str(eid), str(variant), str(rpm0), str(rpm1),
                    str(secs), wav]
            if mode:
                args.append(mode)
            env = dict(os.environ, MOON_SOUND_TRACE="1")
            try:
                p = subprocess.run(args, capture_output=True, text=True, timeout=60, env=env)
                log = (p.stdout or "") + (p.stderr or "")
            except Exception as exc:  # noqa: BLE001
                return self._send(200, json.dumps({"ok": False, "log": f"failed: {exc}"}).encode())
            if not os.path.exists(wav):
                return self._send(200, json.dumps({"ok": False, "log": log}).encode())
            with open(wav, "rb") as f:
                data = f.read()
            with Handler.lock:
                Handler.last_wav = data
        log = "\n".join(l for l in log.splitlines() if not l.startswith("CRITICAL"))
        return self._send(200, json.dumps({"ok": True, "log": log}).encode())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8097)
    ap.add_argument("--host", default="127.0.0.1")
    a = ap.parse_args()
    if not os.path.exists(BIN):
        print(f"sound_lab: binary not found: {BIN} (set MOON_BIN)", file=sys.stderr)
        return 1
    srv = ThreadingHTTPServer((a.host, a.port), Handler)
    print(f"sound_lab: http://{a.host}:{a.port}/  bin={BIN}  iso={ISO}", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
