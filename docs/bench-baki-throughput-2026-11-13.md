# Moon Engine throughput bench — Baki (9800X3D) 2026-11-13

> **Card correction (captain, 2026-12-12): Baki's GPU is an AMD RX 9070 XT (RDNA4), not an RTX 3070.**
> Every "RTX 3070" label in earlier docs is wrong; the numbers below are throughput (CPU), so the label
> does not change them, but never quote the card from an old doc again.
Build: C:\MoonEngine\MoonEngine-console.exe md5 13577A887E704F18B2D2CCE01249BBEB (repo 8450d55)
Command: MoonEngine-console.exe "<GT4 USA v2.00 iso>" --renderer vulkan --drive --config-file <ini> --window 1280x960 --bench-throughput 5
ini: preset=<P>, graphics.scene_scale=<S>, vsync=0, fps_limit=0
Ran via schtasks /IT (interactive session 1, user "or golan").

| case | run1 | run2 | cpu_per_frame (ms) |
|---|---|---|---|
| Performance@100 | 315.4 fps | 329.7 fps | 2.487 / 2.350 |
| Performance@65 | 315.3 | 320.1 | 2.427 / 2.567 |
| Performance@50 | 312.3 | 320.8 | 2.241 / 2.249 |
| Enhanced@100 | 226.2 | 225.3 | 2.899 / 2.898 |

Cortex (GTX 1060 / 5600X) same bench, 2026-11-12, build 0bbbae0: Performance ~396 fps, 2.52 ms wall, cpu 4.72 ms over ~1.9 threads.
