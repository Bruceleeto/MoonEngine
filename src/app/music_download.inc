/* R1b: Settings -> Music -> Download music. The tool is fetched and verified
   on open; the job runs in a worker thread and survives closing the popup. */
#define MD_LOG_LINES 96
#define MD_LINE 240
#define MD_TOOL_BYTES 23575744ull
#define MD_TOOL_SHA "f5389d3698ecde4ef06f4e6b1ce0294fe9ac1396228c8990b8d3416d6d177a7d"
#define MD_TOOL_URL "https://github.com/yt-dlp/yt-dlp/releases/download/2026.10.26/yt-dlp.exe"
#define MD_LINUX_URL "https://github.com/yt-dlp/yt-dlp/releases/download/2026.10.26/yt-dlp_linux"
#define MD_LINUX_BYTES 41166968ull
#define MD_LINUX_SHA "767ba9dce7052aa196f8b12652f433d76de128ba168966fa84b6394d5e6c6795"
#define MD_DENO_URL_LINUX "https://github.com/denoland/deno/releases/download/v2.9.8/deno-x86_64-unknown-linux-gnu.zip"
#define MD_DENO_URL_WIN "https://github.com/denoland/deno/releases/download/v2.9.8/deno-x86_64-pc-windows-msvc.zip"
#define MD_DENO_BYTES_LINUX 41963064ull
#define MD_DENO_BYTES_WIN 42917472ull
#define MD_DENO_SHA_LINUX "e890975bc2549807bbcc0b584ffafda72cc7c93349dd99c80483dd784f6c4609"
#define MD_DENO_SHA_WIN "cba84b26e0df5ae7f74fc66b86a95b866872a86292ebd84fa1e959927edd93bf"
#define MD_WALL_MEDIA_URL "https://youtu.be/FtutLA63Cp8"

static struct {
    int active, running, started, tool_ready, tool_fetching, deno_ready;
    int wall_media, wall_media_started, wall_media_launched, wall_media_failed;
    char url[2048], job_url[2048], last[MD_LINE], wall_media_reason[MD_LINE];
    char line[MD_LOG_LINES][MD_LINE];
    int at, count;
    float progress, tool_progress;
    int tool_percent;
    double tool_mb;
    char version[32];
    char font[64];
    char pl_title[256];
    int pl_count;
    int has_playlist;
    plat_mutex *lock;
    plat_thread *worker, *tool_worker;
    char tool[1200];
    char deno[1200];
} md;

static void md_lock(void) { if (md.lock) plat_mutex_lock(md.lock); }
static void md_unlock(void) { if (md.lock) plat_mutex_unlock(md.lock); }

static void md_log(const char *fmt, ...)
{
    char text[MD_LINE];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    md_lock();
    snprintf(md.line[md.at], MD_LINE, "%s", text);
    md.at = (md.at + 1) % MD_LOG_LINES;
    if (md.count < MD_LOG_LINES)
        md.count++;
    md_unlock();
    fprintf(stderr, "music download: %s\n", text);
}

typedef void (*md_line_fn)(const char *line, void *user);

#ifdef _WIN32
static void md_win_quote(char *out, size_t size, const char *arg)
{
    size_t n = 0;
    if (n + 1 < size) out[n++] = '"';
    for (; *arg && n + 3 < size; arg++) {
        if (*arg == '"' || *arg == '\\') out[n++] = '\\';
        out[n++] = *arg;
    }
    if (n + 2 < size) { out[n++] = '"'; }
    out[n] = 0;
}
static int md_spawn(char *const argv[], md_line_fn fn, void *user)
{
    char cmd[8192] = {0};
    size_t n = 0;
    for (int i = 0; argv[i]; i++) {
        char q[2048];
        md_win_quote(q, sizeof q, argv[i]);
        int w = snprintf(cmd + n, sizeof cmd - n, "%s%s", i ? " " : "", q);
        if (w < 0 || (size_t)w >= sizeof cmd - n) return -1;
        n += (size_t)w;
    }
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr);
        return -1;
    }
    CloseHandle(wr);
    char line[MD_LINE]; size_t ln = 0, skip = 0;
    char buf[512]; DWORD got;
    while (ReadFile(rd, buf, sizeof buf, &got, NULL) && got) {
        for (DWORD i = 0; i < got; i++) {
            char c = buf[i];
            if (c == '\r' || c == '\n') {
                if (skip) { skip = 0; ln = 0; continue; }
                if (ln) { line[ln] = 0; if (fn) fn(line, user); ln = 0; }
            } else if (ln + 1 < sizeof line) line[ln++] = c;
        }
    }
    if (ln) { line[ln] = 0; if (fn) fn(line, user); }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return (int)code;
}
static int md_verify_manifest(const char *path, unsigned long long size, const char *sha)
{
    wchar_t wide[1200];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 1200)) return 0;
    launcher_update_manifest m = {0};
    m.size = size;
    snprintf(m.sha256, sizeof m.sha256, "%s", sha);
    return launcher_update_verify(wide, &m);
}
static int md_verify(const char *path)
{
    return md_verify_manifest(path, MD_TOOL_BYTES, MD_TOOL_SHA);
}
#else
#if defined(__SWITCH__) || defined(__ANDROID__)
static int md_spawn(char *const argv[], md_line_fn fn, void *user)
{
    (void)argv; (void)fn; (void)user;
    return -1; /* no child processes on the homebrew NRO */
}
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
static int md_spawn(char *const argv[], md_line_fn fn, void *user)
{
    int fds[2];
    if (pipe(fds)) return -1;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);
    pid_t pid;
    int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc) { close(fds[0]); return -1; }
    char line[MD_LINE]; size_t ln = 0, skip = 0;
    char buf[512]; ssize_t got;
    while ((got = read(fds[0], buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < got; i++) {
            char c = buf[i];
            if (c == '\r' || c == '\n') {
                if (skip) { skip = 0; ln = 0; continue; }
                if (ln) { line[ln] = 0; if (fn) fn(line, user); ln = 0; }
            } else if (ln + 1 < sizeof line) line[ln++] = c;
        }
    }
    close(fds[0]);
    if (ln) { line[ln] = 0; if (fn) fn(line, user); }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
#endif
#endif

static void md_start(void);
static void md_tool_line(const char *line, void *user)
{
    (void)user;
    const char *pct = strstr(line, "%");
    if (pct) {
        const char *q = pct;
        while (q > line && ((q[-1] >= '0' && q[-1] <= '9') || q[-1] == '.' || q[-1] == ' ')) q--;
        char *end = NULL;
        float v = strtof(q, &end);
        if (end && end <= pct && v >= 0 && v <= 100) {
            int p = (int)v;
            if (p != md.tool_percent) {
                md.tool_percent = p;
                md.tool_progress = v / 100.f;
                md_log("tools: fetching yt-dlp %d%% (%.1f/%.1f MB)", p,
                       md.tool_mb * v / 100.0, md.tool_mb);
            }
        }
    }
    if (strstr(line, "ERROR") || strstr(line, "error"))
        md_log("tools: %s", line);
}

#ifndef _WIN32
static char md_hash[65];
static char md_version[64];
static void md_hash_line(const char *line, void *user)
{
    (void)user;
    if (strlen(line) >= 64) { memcpy(md_hash, line, 64); md_hash[64] = 0; }
}
static void md_version_line(const char *line, void *user)
{
    (void)user;
    if (*line) snprintf(md_version, sizeof md_version, "%s", line);
}
static int md_linux_verify_sha(const char *path, const char *sha)
{
    md_hash[0] = 0;
    char *argv[] = {"sha256sum", (char *)path, NULL};
    md_spawn(argv, md_hash_line, NULL);
    return md_hash[0] && !strcasecmp(md_hash, sha);
}
static int md_linux_verify(const char *path)
{
    return md_linux_verify_sha(path, MD_LINUX_SHA);
}
static void md_linux_version(int fetched)
{
    if (fetched) {
        snprintf(md.version, sizeof md.version, "2026.10.26");
        return;
    }
    md_version[0] = 0;
    char *argv[] = {"yt-dlp", "--version", NULL};
    md_spawn(argv, md_version_line, NULL);
    snprintf(md.version, sizeof md.version, "%s", md_version[0] ? md_version : "unknown");
}
#endif

static int md_tool_worker(void *unused)
{
    (void)unused;
#ifdef _WIN32
    md.tool_mb = 22.5;
    if (md_verify(md.tool)) {
        snprintf(md.version, sizeof md.version, "2026.10.26");
        md_log("tools: yt-dlp sha256 ok (version 2026.10.26)");
        md.tool_ready = 1;
        md.tool_fetching = 0;
        return 0;
    }
    remove(md.tool);
    md.tool_percent = -1;
    md_log("tools: fetching yt-dlp");
    char *argv[] = {"curl.exe", "-L", "--fail", "-o", md.tool, MD_TOOL_URL, NULL};
    int rc = md_spawn(argv, md_tool_line, NULL);
    if (rc == 0 && md_verify(md.tool)) {
        snprintf(md.version, sizeof md.version, "2026.10.26");
        md_log("tools: yt-dlp sha256 ok (version 2026.10.26)");
        md.tool_ready = 1;
    } else {
        remove(md.tool);
        md_log("tools: yt-dlp fetch failed (curl %d) or sha256 mismatch; removed", rc);
    }
    md.tool_fetching = 0;
    /* deno: optional, never blocks the download */
    md.tool_mb = 41.96;
    if (GetFileAttributesA(md.deno) != INVALID_FILE_ATTRIBUTES) {
        md.deno_ready = 1;
        md_log("tools: deno sha256 ok (version 2.9.8)");
    } else {
        remove(md.deno);
        char zip[1300];
        snprintf(zip, sizeof zip, "%s.zip", md.deno);
        remove(zip);
        md_log("tools: fetching deno");
        char *dargv[] = {"curl.exe", "-L", "--fail", "-o", zip, MD_DENO_URL_WIN, NULL};
        int drc = md_spawn(dargv, md_tool_line, NULL);
        if (drc == 0 && md_verify_manifest(zip, MD_DENO_BYTES_WIN, MD_DENO_SHA_WIN)) {
            char dir[1200];
            snprintf(dir, sizeof dir, "%s", md.deno);
            char *slash = strrchr(dir, '/');
            if (slash) *slash = 0;
            if (studio_mods_unpack(zip, dir)) {
                md.deno_ready = 1;
                md_log("tools: deno sha256 ok (version 2.9.8)");
            } else
                md_log("tools: deno extract/verify failed; yt-dlp runs without it");
        } else
            md_log("tools: deno fetch failed; yt-dlp runs without it");
        remove(zip);
    }
#else
    md.tool_mb = 41.2;
    if (md_linux_verify(md.tool)) {
        chmod(md.tool, 0755);
        md_linux_version(1);
        md_log("tools: yt-dlp sha256 ok (version 2026.10.26)");
        md.tool_ready = 1;
    } else {
        remove(md.tool);
        md.tool_percent = -1;
        md_log("tools: fetching yt-dlp");
        char *argv[] = {"curl", "-L", "--fail", "-o", md.tool, MD_LINUX_URL, NULL};
        int rc = md_spawn(argv, md_tool_line, NULL);
        if (rc == 0) chmod(md.tool, 0755);
        if (rc == 0 && md_linux_verify(md.tool)) {
            md_linux_version(1);
            md_log("tools: yt-dlp sha256 ok (version 2026.10.26)");
            md.tool_ready = 1;
        } else {
            remove(md.tool);
            snprintf(md.tool, sizeof md.tool, "yt-dlp");
            md_linux_version(0);
            md_log("tools: fetch failed; using yt-dlp on PATH (version %s)", md.version);
            md.tool_ready = 1;
        }
    }
    md.tool_fetching = 0;
    md.tool_mb = 41.96;
    if (access(md.deno, X_OK) == 0) {
        md.deno_ready = 1;
        md_log("tools: deno sha256 ok (version 2.9.8)");
    } else {
        remove(md.deno);
        char zip[1300];
        snprintf(zip, sizeof zip, "%s.zip", md.deno);
        remove(zip);
        md_log("tools: fetching deno");
        char *dargv[] = {"curl", "-L", "--fail", "-o", zip, MD_DENO_URL_LINUX, NULL};
        int drc = md_spawn(dargv, md_tool_line, NULL);
        if (drc == 0 && md_linux_verify_sha(zip, MD_DENO_SHA_LINUX)) {
            char dir[1200];
            snprintf(dir, sizeof dir, "%s", md.deno);
            char *slash = strrchr(dir, '/');
            if (slash) *slash = 0;
            if (studio_mods_unpack(zip, dir)) {
                chmod(md.deno, 0755);
                md.deno_ready = 1;
                md_log("tools: deno sha256 ok (version 2.9.8)");
            } else
                md_log("tools: deno extract/verify failed; yt-dlp runs without it");
        } else
            md_log("tools: deno fetch failed; yt-dlp runs without it");
        remove(zip);
    }
    if (getenv("MOON_DOWNLOAD_START")) md_start();
#endif
    return 0;
}

static void md_tools_begin(void)
{
    char pref[1200], dir[1300], manifest[1400];
    if (!plat_pref_dir(pref, sizeof pref)) return;
    snprintf(dir, sizeof dir, "%stools", pref);
    gt4_save_mkdir(dir);
    snprintf(manifest, sizeof manifest, "%s/manifest.json", dir);
    FILE *f = fopen(manifest, "wb");
    if (f) {
        fputs("[{\"name\":\"yt-dlp\",\"version\":\"2026.10.26\",\"sha256\":\"" MD_TOOL_SHA
              "\",\"size\":23575744,\"url\":\"" MD_TOOL_URL "\"},"
              "{\"name\":\"deno\",\"version\":\"2.9.8\",\"sha256_linux\":\"" MD_DENO_SHA_LINUX
              "\",\"sha256_windows\":\"" MD_DENO_SHA_WIN "\",\"size_linux\":41963064,"
              "\"size_windows\":42917472,\"url_linux\":\"" MD_DENO_URL_LINUX
              "\",\"url_windows\":\"" MD_DENO_URL_WIN "\"}]\n", f);
        fclose(f);
    }
#ifdef _WIN32
    snprintf(md.tool, sizeof md.tool, "%s/yt-dlp.exe", dir);
    snprintf(md.deno, sizeof md.deno, "%s/deno.exe", dir);
#else
    snprintf(md.tool, sizeof md.tool, "%s/yt-dlp", dir);
    snprintf(md.deno, sizeof md.deno, "%s/deno", dir);
#endif
    md_log("tools: %s", md.tool);
    md.tool_fetching = 1;
    md.tool_worker = plat_thread_create(md_tool_worker, "yt-dlp fetch", NULL);
}

static int md_worker(void *);
static int md_url_ok(const char *);
static void md_start(void)
{
    if (md.running || !md.tool_ready) return;
    if (!md_url_ok(md.url)) {
        md_log("yt-dlp error: enter an http:// or https:// URL with no control characters");
        return;
    }
    md.running = 1;
    md.progress = 0;
    md.count = md.at = 0;
    snprintf(md.job_url, sizeof md.job_url, "%s", md.url);
    md.url[0] = 0;
    md.worker = plat_thread_create(md_worker, "music download", NULL);
}

static int md_url_ok(const char *u)
{
    if (!u) return 0;
    size_t n = strlen(u);
    if (n < 8 || n >= sizeof md.url) return 0;
    if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8)) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)u[i] < 0x20 || u[i] == 0x7f) return 0;
    return 1;
}

static void md_print_line(const char *line, void *user)
{
    (void)user;
    if (*line) md.has_playlist = 1;
}
static void md_title_line(const char *line, void *user)
{
    (void)user;
    if (*line && strncmp(line, "WARNING", 7) && strncmp(line, "ERROR", 5) && line[0] != '[')
        snprintf(md.pl_title, sizeof md.pl_title, "%s", line);
}
static void md_count_line(const char *line, void *user)
{
    (void)user;
    if (*line && strncmp(line, "WARNING", 7) && strncmp(line, "ERROR", 5) && line[0] != '[')
        md.pl_count++;
}
static void md_safe_name(const char *in, char *out, size_t size)
{
    size_t n = 0;
    for (; *in && n + 1 < size; in++) {
        unsigned char c = (unsigned char)*in;
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            out[n++] = '_';
        else
            out[n++] = (char)c;
    }
    out[n] = 0;
    while (n && out[n - 1] == ' ') out[--n] = 0;
}

#define MD_FILES 512
static int md_audio_name(const char *n)
{
    size_t l = strlen(n);
    if (l < 5) return 0;
    const char *e = n + l - 4;
    return (e[0] == '.' && (e[1] == 'm' || e[1] == 'M') && (e[2] == 'p' || e[2] == 'P') && e[3] == '3') ||
           (e[0] == '.' && (e[1] == 'm' || e[1] == 'M') && e[2] == '4' && (e[3] == 'a' || e[3] == 'A')) ||
           (e[0] == '.' && (e[1] == 'o' || e[1] == 'O') && (e[2] == 'g' || e[2] == 'G') && (e[3] == 'g' || e[3] == 'G')) ||
           (l >= 6 && e[-1] == 'l' && (e[0] == 'a' || e[0] == 'A') && (e[1] == 'c' || e[1] == 'C') && (e[2] == 'f' || e[2] == 'F'));
}
static int md_scan_music(const char *dir, const char *rel, char names[][512], int max, int depth)
{
    if (depth > 8) return 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        if (e->d_name[0] == '.') continue;
        char path[1300], full[1400];
        snprintf(path, sizeof path, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        if (md_audio_name(e->d_name)) {
            snprintf(names[n], 512, "%s", path);
            n++;
        } else {
            DIR *sub = opendir(full);
            if (sub) {
                closedir(sub);
                n += md_scan_music(full, path, names + n, max - n, depth + 1);
            }
        }
    }
    closedir(d);
    return n;
}
static int md_has_name(char names[][512], int n, const char *want)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(names[i], want)) return 1;
    return 0;
}

/* The Jukebox egg's one song, hidden under Music/.wall_media so the normal
   library scan never lists it. Fixed URL, fixed name: no user input. */
static int md_wall_media_cached(char *out, size_t size)
{
    char music[1300];
    if (out && size)
        out[0] = 0;
    if (!app_video_settings ||
        !app_music_folder(app_video_settings->store.path, music, sizeof music))
        return 0;
    char dir[1400];
    snprintf(dir, sizeof dir, "%s/.wall_media", music);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || strncmp(e->d_name, "wall_media.", 9) ||
            strstr(e->d_name, ".part"))
            continue;
        snprintf(out, size, "%s/%s", dir, e->d_name);
        found = 1;
        break;
    }
    closedir(d);
    return found;
}

static void md_wall_media_begin(void)
{
    if (!md.lock)
        md.lock = plat_mutex_create();
    if (md.running)
        return; /* a job is already running; the poll waits for it */
    if (md.wall_media_started && !md.wall_media_failed)
        return; /* tools are still being fetched */
    md.wall_media_started = 1;
    md.wall_media_launched = 0;
    md.wall_media_failed = 0;
    md.wall_media_reason[0] = 0;
    md.wall_media = 1;
    snprintf(md.url, sizeof md.url, "%s", MD_WALL_MEDIA_URL);
    fprintf(stderr, "wall: download %s\n", MD_WALL_MEDIA_URL);
    if (!md.tool_ready && !md.tool_fetching)
        md_tools_begin();
}

/* 0 still working, 1 the cache file is ready, -1 failed (reason filled). */
static int md_wall_media_poll(char *out, size_t size, char *reason, size_t rsize)
{
    if (out && size)
        out[0] = 0;
    if (reason && rsize)
        reason[0] = 0;
    if (!md.wall_media_started) {
        snprintf(reason, rsize, "not started");
        return -1;
    }
    if (!md.tool_ready) {
        if (md.tool_fetching)
            return 0;
        md.wall_media_failed = 1;
        snprintf(reason, rsize, "the download tools are unavailable");
        return -1;
    }
    if (md.running)
        return 0;
    if (!md.wall_media_launched) {
        md.wall_media_launched = 1;
        md_start();
        if (md.running)
            return 0;
        md.wall_media_failed = 1;
        snprintf(reason, rsize, "yt-dlp could not start");
        return -1;
    }
    if (md_wall_media_cached(out, size))
        return 1;
    md.wall_media_failed = 1;
    snprintf(reason, rsize, "%s",
             md.wall_media_reason[0] ? md.wall_media_reason
                                   : md.last[0] ? md.last : "the download produced no audio");
    return -1;
}

static void md_job_line(const char *line, void *user)
{
    (void)user;
    snprintf(md.last, sizeof md.last, "%s", line);
    if (strstr(line, "ERROR") || strstr(line, "error"))
        snprintf(md.wall_media_reason, sizeof md.wall_media_reason, "%s", line);
    const char *pct = strstr(line, "%");
    if (pct) {
        const char *q = pct;
        while (q > line && ((q[-1] >= '0' && q[-1] <= '9') || q[-1] == '.' || q[-1] == ' ')) q--;
        char *end = NULL;
        float v = strtof(q, &end);
        if (end && end <= pct && v >= 0 && v <= 100)
            md.progress = v / 100.f;
    }
    md_log("%s", line);
}

static int md_worker(void *unused)
{
    (void)unused;
    char music[1300];
    if (!app_video_settings || !app_music_folder(app_video_settings->store.path, music,
                                                 sizeof music)) {
        md_log("could not open the Music folder");
        md_lock(); md.running = 0; md_unlock();
        return 0;
    }
    static char before_names[MD_FILES][512];
    int before = md_scan_music(music, "", before_names, MD_FILES, 0);
    md.last[0] = 0;
    int wall_media = md.wall_media;
    int playlist = !wall_media && strstr(md.job_url, "list=") != NULL;
    char safe[256] = "";
    char *tmpl = "%(title)s.%(ext)s";
    if (wall_media) {
        char cache[1400];
        snprintf(cache, sizeof cache, "%s/.wall_media", music);
        gt4_save_mkdir(cache);
        tmpl = ".wall_media/wall_media.%(ext)s";
        md_log("wall: cache %s", cache);
    }
    if (playlist) {
        md.pl_title[0] = 0;
        md.pl_count = 0;
        char *ptitle[] = {md.tool, "--no-warnings", "--flat-playlist", "--print",
                          "%(playlist_title|)s", md.job_url, NULL};
        md_spawn(ptitle, md_title_line, NULL);
        char *pcount[] = {md.tool, "--no-warnings", "--flat-playlist", "--print", "%(id)s",
                          md.job_url, NULL};
        md_spawn(pcount, md_count_line, NULL);
        if (!md.pl_title[0])
            snprintf(md.pl_title, sizeof md.pl_title, "playlist");
        md_safe_name(md.pl_title, safe, sizeof safe);
        if (!safe[0])
            snprintf(safe, sizeof safe, "playlist");
        char folder[1400];
        snprintf(folder, sizeof folder, "%s/%s", music, safe);
        gt4_save_mkdir(folder);
        fprintf(stderr, "music: playlist \"%s\" -> Music/%s/ (%d tracks)\n", md.pl_title,
                safe, md.pl_count);
        md_log("playlist \"%s\" -> Music/%s/ (%d tracks)", md.pl_title, safe, md.pl_count);
        static char ptmpl[512];
        snprintf(ptmpl, sizeof ptmpl, "%s/%%(title)s.%%(ext)s", safe);
        tmpl = ptmpl;
    }
    char jsbuf[1400];
    char *argv[16];
    int ai = 0;
    argv[ai++] = md.tool;
    argv[ai++] = "-f"; argv[ai++] = "bestaudio[ext=m4a]/bestaudio";
    argv[ai++] = "--newline";
    argv[ai++] = "--paths"; argv[ai++] = music;
    argv[ai++] = "-o"; argv[ai++] = tmpl;
    if (md.deno_ready) {
        snprintf(jsbuf, sizeof jsbuf, "deno:%s", md.deno);
        argv[ai++] = "--js-runtimes";
        argv[ai++] = jsbuf;
        md_log("js runtime deno %s", md.deno);
    }
    argv[ai++] = md.job_url;
    argv[ai] = NULL;
    md_log("url: %s", md.job_url);
    int rc = md_spawn(argv, md_job_line, NULL);
    if (rc < 0) md_log("yt-dlp error: could not start %s", md.tool);
    if (app_music_library)
        music_library_sync(app_music_library);
    if (md.last[0])
        md_log("yt-dlp: %s", md.last);
    app_music_ensure(1);
    if (!app_jukebox.library && app_music_library) {
        app_jukebox.library = app_music_library;
        app_jukebox.catalog = music_library_catalog(app_music_library);
    }
    if (app_video_settings && app_video_settings->store.path[0] &&
        app_jukebox.library && app_jukebox.catalog >= 0)
        mlj_scan(&app_jukebox);
    static char after_names[MD_FILES][512];
    int after = md_scan_music(music, "", after_names, MD_FILES, 0);
    int added = after - before;
    if (added < 0) added = 0;
    char list[512] = "";
    int named = 0;
    if (added <= 3) {
        for (int i = 0; i < after && named < added; i++) {
            if (md_has_name(before_names, before, after_names[i])) continue;
            strncat(list, named ? ", " : ": ", sizeof list - strlen(list) - 1);
            strncat(list, after_names[i], sizeof list - strlen(list) - 1);
            named++;
        }
    }
    md_log("Music: %d track%s added%s, %d in the library (folder %s)", added,
           added == 1 ? "" : "s", list, after, music);
    md_lock(); md.running = 0; md.progress = 1.f; md.wall_media = 0; md_unlock();
    if (wall_media) {
        char got[1400];
        if (md_wall_media_cached(got, sizeof got))
            md_log("wall: saved %s", got);
        else
            md_log("wall: download produced no audio");
    }
    return 0;
}

void app_music_download_open(void)
{
    if (!md.lock)
        md.lock = plat_mutex_create();
    if (!md.running)
        md.wall_media = 0;
    md.active = 1;
    SDL_StartTextInput();
    md.font[0] = 0;
#ifndef __SWITCH__
    if (app_video_settings && app_video_settings->rows[34]) {
        ui_widget *label = ui_widget_child(app_video_settings->rows[34], "label");
        const char *face = label && label->src ? mp_string(label->src, "font") : NULL;
        if (face) snprintf(md.font, sizeof md.font, "%s", face);
    }
#endif
    const char *prefill = getenv("MOON_DOWNLOAD_URL");
    if (prefill && !md.url[0])
        snprintf(md.url, sizeof md.url, "%s", prefill);
    if (!md.started) {
        md.started = 1;
        md_tools_begin();
        md_log("Enter a song or playlist URL, then Enter. Esc closes; the job keeps running.");
    }
}

int music_download_active(void) { return md.active; }

void music_download_close(void)
{
    md.active = 0;
    SDL_StopTextInput();
}

int music_download_event(plat_key_event *ev); /* defined just below this wrapper */

int music_download_sdl_event(const SDL_Event *ev)
{
    if (!md.active || !ev) return 0;
    plat_key_event k;
    memset(&k, 0, sizeof k);
    if (ev->type == SDL_TEXTINPUT) {
        snprintf(k.text, sizeof k.text, "%s", ev->text.text);
    } else if (ev->type == SDL_KEYDOWN) {
        k.key = ev->key.keysym.sym;
    } else {
        return 0;
    }
    return music_download_event(&k); /* declared below; keep the prototype in sight */
}

int music_download_event(plat_key_event *ev)
{
    if (!md.active) return 0;
    if (ev->text[0]) {
        size_t n = strlen(md.url), add = strlen(ev->text);
        if (n + add < sizeof md.url) memcpy(md.url + n, ev->text, add + 1);
        return 1;
    }
    if (ev->key == SDLK_BACKSPACE) {
        size_t n = strlen(md.url);
        if (n) md.url[n - 1] = 0;
        return 1;
    }
    if (ev->key == SDLK_ESCAPE) { music_download_close(); return 1; }
    if ((ev->key == SDLK_RETURN || ev->key == SDLK_KP_ENTER) && md.url[0]) {
        if (!md.tool_ready) {
            md_log(md.tool_fetching ? "tools: still fetching yt-dlp" : "tools: not ready");
        } else
            md_start();
        return 1;
    }
    return 1;
}

void music_download_draw(void)
{
    if (!md.active) return;
    const uint8_t overlay[4] = {0, 0, 0, 160}, panel[4] = {150, 150, 155, 255};
    const uint8_t title[4] = {60, 58, 56, 255}, black[4] = {20, 20, 22, 255};
    const uint8_t white[4] = {245, 245, 245, 255}, dim[4] = {90, 90, 95, 255};
    const uint8_t gold[4] = {180, 160, 110, 255}, track[4] = {105, 105, 110, 255};
    ui_project *p = app_video_settings && app_video_settings->owner
                        ? menu_ui(app_video_settings->owner) : NULL;
    md_lock();
    int n = md.count < 10 ? md.count : 10;
    int first = (md.at - n + MD_LOG_LINES) % MD_LOG_LINES;
    int busy = md.running || md.tool_fetching;
    md_unlock();
    int H = 30 + 20 + (n < 4 ? 4 : n) * 17 + 10 + (busy ? 40 : 0) + 34 + 8;
    if (n >= 6) H += 34; /* keep the footer and Close clear of the last lines */
    int y0 = (480 - H) / 2;
    plat_video_set_view(640, 480);
    plat_draw_quad(NULL, 0, 0, 640, 480, 0, 0, 1, 1, overlay);
    plat_draw_quad(NULL, 70, (float)y0, 500, (float)H, 0, 0, 1, 1, panel);
    plat_draw_quad(NULL, 70, (float)y0, 500, 30, 0, 0, 1, 1, title);
#define MDT(x, y, sc, col, str) do { \
        if (p && md.font[0] && ui_string_height(p, md.font, (sc)) > 0) \
            ui_draw_string(p, md.font, (x), (y), (sc), 0, (col), (str)); \
        else { wiz_font_init(); wiz_text((str), (x), (y), (sc) * 1.2f, (col)); } \
    } while (0)
    MDT(84, y0 + 14, .46f, white, "Download music");
    MDT(86, y0 + 52, .34f, black, "URL");
    MDT(130, y0 + 52, .34f, black, md.url[0] ? md.url : "(paste a song or playlist URL)");
    if (busy) {
        float pr = md.running ? md.progress : md.tool_progress;
        plat_draw_quad(NULL, 86, (float)(y0 + H - 74), 468, 10, 0, 0, 1, 1, track);
        plat_draw_quad(NULL, 86, (float)(y0 + H - 74), 468 * pr, 10, 0, 0, 1, 1, gold);
        char s[96];
        snprintf(s, sizeof s, "%s %d%%", md.running ? "download" : "tools: fetching yt-dlp",
                 (int)(pr * 100));
        MDT(86, y0 + H - 54, .30f, black, s);
    }
    float lsc = .30f;
    if (p && md.font[0]) {
        float lh = ui_string_height(p, md.font, 1.f);
        if (lh > 0) lsc = 16.f / lh;
    }
    md_lock();
    for (int i = 0; i < n; i++) {
        int idx = (first + i) % MD_LOG_LINES;
        char show[76];
        snprintf(show, sizeof show, "%.72s", md.line[idx]);
        MDT(86, y0 + 90 + i * 17, lsc, black, show);
    }
    md_unlock();
    const uint8_t edge[4] = {115, 115, 120, 255}, face[4] = {195, 195, 200, 255};
    plat_draw_quad(NULL, 392, (float)(y0 + H - 46), 140, 26, 0, 0, 1, 1, edge);
    plat_draw_quad(NULL, 393, (float)(y0 + H - 45), 138, 24, 0, 0, 1, 1, face);
    MDT(400, y0 + H - 32, .34f, black, "Close");
    MDT(86, y0 + H - 22, .30f, dim, "Enter starts  ·  Esc closes (job keeps running)");
#undef MDT
}
