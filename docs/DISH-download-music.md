# DISH — Download music (in progress, spec being collected with Boss 2026-11-23)

Status: SPEC. Nothing dispatched, nothing pushed.

## What
Settings -> under the "Custom music" toggle -> a new row **"Download music"**.
Press it: small popup with a URL field (song or playlist), press Enter, the popup shows a
scrolling log: what downloaded, and whether it succeeded. Close button.

## Tools (agreed with Boss)
- We create `tools/` in the user folder and manage it ourselves:
  `tools/manifest.json` = name, version, sha256, size for every tool we manage.
- yt-dlp is **not baked into the exe**. 22.5 MB once, and a frozen yt-dlp dies when the
  sites move. Measured 2026-11-23 (release 2026.10.26): yt-dlp.exe 22.5 MB / 23,575,744 B,
  x86 17.8 MB, the 2.9 MB asset is a `#!/usr/bin/env python3` zipapp (needs Python, useless
  on Windows). No smaller fork both works and covers playlists.
- Download happens on **first use, never on launch**. Boot must never wait on the network;
  a fresh offline install still has to play.
- Integrity = size + sha256 from the manifest, checked on the same press that needs the tool.
  Missing / short / wrong hash -> refetch. `mods/` is excluded from the check (separate dish).
- No boot-time gate. A background stat at launch is allowed; a bar may only appear while
  something is actually downloading.

## Rules that apply
- LAW 12: off by default; with custom music off, the settings page is exactly as it is today.
- Audio only, `-f bestaudio[ext=m4a]/bestaudio` so nothing needs a transcoder.
- Playlist -> `Music/<playlist name>/`; subfolder = artist to the jukebox.
- Report the real outcome: filename, duration, and the jukebox's own `added=N`. Never a
  spinner that lies; surface yt-dlp's stderr instead of swallowing it.
- Android cannot exec a bundled binary -> the row stays hidden there (honest limit).
- Clone the save-name text input (`save_ui.c:216 SDL_StartTextInput`) and `menu_confirm`
  (`menu_save.inc:574`) shapes; no new navigation model.

## Open — more items being added by Boss
- (collecting)
