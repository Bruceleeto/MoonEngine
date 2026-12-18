/* P: the GitHub release check of stable builds (see app_update.h). PC only;
   no game simulation, disc data or save is involved. */
#include "app_update.h"
#include "launcher_update.h" /* MOON_VERSION */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UPDATE_REPO "CastleLine/MoonEngine"
#if defined(_WIN32)
#define UPDATE_ASSET_SUFFIX "-win64.zip"
#elif defined(__ANDROID__)
#define UPDATE_ASSET_SUFFIX "-android.apk"
#elif defined(__SWITCH__)
#define UPDATE_ASSET_SUFFIX "-switch.nro"
#else
#define UPDATE_ASSET_SUFFIX "-linux-x86_64.tar.gz"
#endif

/* Which feed the studio reads. Stable = GitHub's "latest" release, which
   GitHub never answers with a pre-release; nightly = the newest release of any
   kind, so a pre-release is the nightly and stable users never see it. */
static int update_nightly;
void app_update_set_channel(int nightly) { update_nightly = nightly ? 1 : 0; }
int app_update_channel(void) { return update_nightly; }
const char *app_update_feed(void)
{
#if MOON_DEV_BUILD
    const char *env = getenv("MOON_UPDATE_FEED"); /* tests: point at a local feed */
    if (env && *env)
        return env;
#endif
    return update_nightly ? "https://api.github.com/repos/" UPDATE_REPO "/releases?per_page=1"
                          : "https://api.github.com/repos/" UPDATE_REPO "/releases/latest";
}
/* a list answer ("[{...}]") starts at its first object; a single release is
   already an object, so both start at the first '{' */
static const char *release_object(const char *json)
{
    return json ? strchr(json, '{') : NULL;
}

/* X.Y.Z, no leading zeros; 1 when remote is newer than local */
static int version_parts(const char *s, unsigned v[3])
{
    for (int k = 0; k < 3; k++) {
        if (!isdigit((unsigned char)*s) || (*s == '0' && isdigit((unsigned char)s[1])))
            return 0;
        unsigned n = 0;
        while (isdigit((unsigned char)*s)) {
            n = n * 10 + (unsigned)(*s++ - '0');
            if (n > 1000000)
                return 0;
        }
        v[k] = n;
        if (k < 2 && *s++ != '.')
            return 0;
    }
    return !*s;
}
static int newer(const char *remote, const char *local)
{
    unsigned a[3], b[3];
    if (!version_parts(remote, a) || !version_parts(local, b))
        return 0;
    for (int k = 0; k < 3; k++)
        if (a[k] != b[k])
            return a[k] > b[k];
    return 0;
}

/* ---- the release JSON: a small walker, only what the update needs ---- */
static void ws(const char **s)
{
    while (isspace((unsigned char)**s))
        ++*s;
}
static int jstr(const char **s, char *out, size_t cap)
{
    if (**s != '"')
        return 0;
    ++*s;
    size_t n = 0;
    while (**s && **s != '"') {
        char c = *(*s)++;
        if (c == '\\') {
            c = *(*s)++;
            if (!c)
                return 0;
            if (c == 'u') { /* names/urls/versions are ASCII; anything else is replaced */
                for (int i = 0; i < 4; i++)
                    if (!isxdigit((unsigned char)*(*s)++))
                        return 0;
                c = '?';
            } else if (c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f')
                c = ' ';
        }
        if (out && n + 1 < cap)
            out[n++] = c;
        else if (out)
            return 0;
    }
    if (**s != '"')
        return 0;
    ++*s;
    if (out)
        out[n] = 0;
    return 1;
}
static int jskip(const char **s, int depth)
{
    ws(s);
    if (depth > 32)
        return 0;
    if (**s == '"')
        return jstr(s, NULL, 0);
    if (**s == '{' || **s == '[') {
        char close = **s == '{' ? '}' : ']';
        ++*s;
        ws(s);
        if (**s == close) {
            ++*s;
            return 1;
        }
        for (;;) {
            if (close == '}') {
                ws(s);
                if (!jstr(s, NULL, 0))
                    return 0;
                ws(s);
                if (*(*s)++ != ':')
                    return 0;
            }
            if (!jskip(s, depth + 1))
                return 0;
            ws(s);
            if (**s == close) {
                ++*s;
                return 1;
            }
            if (*(*s)++ != ',')
                return 0;
        }
    }
    const char *start = *s;
    while (**s && (isalnum((unsigned char)**s) || strchr("+-.", **s)))
        ++*s;
    return *s > start;
}
static int jnum(const char **s, unsigned long long *out)
{
    ws(s);
    if (!isdigit((unsigned char)**s))
        return 0;
    unsigned long long n = 0;
    while (isdigit((unsigned char)**s)) {
        n = n * 10 + (unsigned)(*(*s)++ - '0');
        if (n > (1ull << 31))
            return 0;
    }
    *out = n;
    return 1;
}
/* one object's members: fn(key, cursor at the value) consumes the value or returns 0 to skip */
typedef int (*member_fn)(void *ctx, const char *key, const char **s);
static int json_object(const char **s, member_fn fn, void *ctx)
{
    ws(s);
    if (*(*s)++ != '{')
        return 0;
    ws(s);
    if (**s == '}') {
        ++*s;
        return 1;
    }
    for (;;) {
        char key[64];
        ws(s);
        if (!jstr(s, key, sizeof key))
            return 0;
        ws(s);
        if (*(*s)++ != ':')
            return 0;
        ws(s);
        const char *before = *s;
        int took = fn(ctx, key, s);
        if (took < 0)
            return 0;
        if (!took) {
            *s = before;
            if (!jskip(s, 1))
                return 0;
        }
        ws(s);
        if (**s == '}') {
            ++*s;
            return 1;
        }
        if (*(*s)++ != ',')
            return 0;
    }
}
typedef struct {
    char name[160], url[1024], digest[80];
    unsigned long long size;
} asset_fields;
static int asset_member(void *ctx, const char *key, const char **s)
{
    asset_fields *a = ctx;
    if (!strcmp(key, "name"))
        return jstr(s, a->name, sizeof a->name) ? 1 : -1;
    if (!strcmp(key, "browser_download_url"))
        return jstr(s, a->url, sizeof a->url) ? 1 : -1;
    if (!strcmp(key, "digest"))
        return **s == '"' ? (jstr(s, a->digest, sizeof a->digest) ? 1 : -1) : 0;
    if (!strcmp(key, "size"))
        return jnum(s, &a->size) ? 1 : -1;
    return 0;
}
typedef struct {
    char tag[64], want[200];
    int draft, prerelease, found;
    asset_fields asset;
} release_fields;
static int release_member(void *ctx, const char *key, const char **s)
{
    release_fields *r = ctx;
    if (!strcmp(key, "tag_name"))
        return jstr(s, r->tag, sizeof r->tag) ? 1 : -1;
    if (!strcmp(key, "draft") || !strcmp(key, "prerelease")) {
        int v = !strncmp(*s, "true", 4);
        if (!strncmp(*s, "true", 4) || !strncmp(*s, "false", 5)) {
            *s += v ? 4 : 5;
            *(!strcmp(key, "draft") ? &r->draft : &r->prerelease) = v;
            return 1;
        }
        return -1;
    }
    if (!strcmp(key, "assets")) {
        if (*(*s)++ != '[')
            return -1;
        ws(s);
        if (**s == ']') {
            ++*s;
            return 1;
        }
        for (;;) {
            asset_fields a;
            memset(&a, 0, sizeof a);
            if (!json_object(s, asset_member, &a))
                return -1;
            size_t n = strlen(a.name), m = strlen(r->want);
            if (!r->found && n >= m && !strcmp(a.name + n - m, r->want)) {
                r->asset = a;
                r->found = 1;
            }
            ws(s);
            if (**s == ']') {
                ++*s;
                return 1;
            }
            if (*(*s)++ != ',')
                return -1;
        }
    }
    return 0;
}
int app_update_parse_release(const char *json, const char *asset_suffix, app_update_release *out)
{ return app_update_parse_release_ex(json, asset_suffix, 0, out); }
int app_update_parse_release_ex(const char *json, const char *asset_suffix, int allow_prerelease,
                                app_update_release *out)
{
    release_fields r;
    memset(&r, 0, sizeof r);
    memset(out, 0, sizeof *out);
    json = release_object(json);
    const char *s = json, *tag;
    if (!json || !asset_suffix)
        return 0;
    if (!json_object(&s, release_member, &r) || r.draft || (r.prerelease && !allow_prerelease))
        return 0;
    tag = r.tag[0] == 'v' || r.tag[0] == 'V' ? r.tag + 1 : r.tag;
    if (strlen(tag) >= sizeof out->version || !newer(tag, "0.0.0"))
        return 0;
    /* the asset this platform needs: MoonEngine-<version><suffix> */
    char want[200];
    snprintf(want, sizeof want, "MoonEngine-%s%s", tag, asset_suffix);
    snprintf(r.want, sizeof r.want, "%s", want);
    s = json;
    memset(&r.asset, 0, sizeof r.asset);
    r.found = 0;
    if (!json_object(&s, release_member, &r) || !r.found || strcmp(r.asset.name, want))
        return 0;
    /* only GitHub's own HTTPS download, a known size and its SHA-256 */
#if MOON_DEV_BUILD
    int dev_fake = getenv("MOON_UPDATE_FAKE") && !strncmp(r.asset.url, "http://127.0.0.1:", 17);
#else
    int dev_fake = 0;
#endif
    if (!dev_fake &&
        (strncmp(r.asset.url, "https://github.com/" UPDATE_REPO "/releases/download/",
                 strlen("https://github.com/" UPDATE_REPO "/releases/download/")) ||
         strstr(r.asset.url, "..") || !r.asset.size || strncmp(r.asset.digest, "sha256:", 7) ||
         strlen(r.asset.digest + 7) != 64))
        return 0;
    for (int i = 0; i < 64; i++)
        if (!isxdigit((unsigned char)r.asset.digest[7 + i]))
            return 0;
    snprintf(out->version, sizeof out->version, "%s", tag);
    snprintf(out->url, sizeof out->url, "%s", r.asset.url);
    for (int i = 0; i < 64; i++)
        out->sha256[i] = (char)tolower((unsigned char)r.asset.digest[7 + i]);
    out->sha256[64] = 0;
    out->size = r.asset.size;
    return 1;
}

const char *app_update_final_text(void)
{
#if defined(__ANDROID__)
    return "Confirm install in Android";
#elif defined(__SWITCH__)
    return "Relaunch from hbmenu to apply";
#elif defined(_WIN32)
    return "Restart MoonEngine to apply";
#else
    return "Restart to finish";
#endif
}

/* The Android installer hand-off: a FileProvider content:// URI and the APK
   MIME type. Pure so the host test can assert both strings. */
int app_update_android_intent(const char *apk_path, const char *authority, char *uri,
                              size_t uri_n, char *mime, size_t mime_n)
{
    const char *base;
    if (!apk_path || !authority || !uri || !uri_n || !mime || !mime_n)
        return 0;
    base = strrchr(apk_path, '/');
    base = base ? base + 1 : apk_path;
    if (!*base || strstr(base, "..") || strchr(base, '\\'))
        return 0;
    snprintf(uri, uri_n, "content://%s/%s", authority, base);
    snprintf(mime, mime_n, "application/vnd.android.package-archive");
    return 1;
}

#ifndef _WIN32
/* The rename order shared by the Linux and Switch swaps: target -> old,
   fresh -> target, and put the old file back if the second rename fails. */
int app_update_swap_paths(const char *target, const char *fresh, const char *old)
{
    if (!target || !fresh || !old)
        return 0;
    remove(old);
    if (rename(target, old) != 0)
        return 0;
    if (rename(fresh, target) != 0) {
        rename(old, target);
        return 0;
    }
    return 1;
}
#endif

/* MOON_UPDATE_FORCE: the tests build the Windows path in dev builds too */
#if defined(_WIN32) && (!MOON_DEV_BUILD || defined(MOON_UPDATE_FORCE))
#include "app_update_win.inc"
#elif defined(__ANDROID__)
#include "app_update_android.inc"
#elif defined(__SWITCH__)
#include "app_update_switch.inc"
#elif !defined(_WIN32) && !defined(MOON_NO_CURL) /* no libcurl: the stubs below */
#include "app_update_linux.inc"
void app_update_start(int enabled)
{
    const char *tf = getenv("MOON_UPDATE_TEST_TAR");
    if (tf && *tf) {
        snprintf(lup_dir, sizeof lup_dir, "/tmp/moon-update-test");
        snprintf(lup_exe, sizeof lup_exe, "MoonEngine");
        mkdir(lup_dir, 0755);
        FILE *f = fopen(tf, "rb");
        if (!f) return;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        unsigned char *p = n > 0 ? malloc((size_t)n) : NULL;
        int ok = p && fread(p, 1, (size_t)n, f) == (size_t)n;
        fclose(f);
        if (ok) {
            fprintf(stderr, "tar test: %s %ld bytes\n", tf, n);
            tar_unpack(p, (size_t)n);
        }
        free(p);
        return;
    }
    if (!enabled) return;
    char exe[1024];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return;
    exe[n] = 0;
    snprintf(lup_dir, sizeof lup_dir, "%s", exe);
    char *slash = strrchr(lup_dir, '/');
    if (slash) *slash = 0;
    snprintf(lup_exe, sizeof lup_exe, "%s", slash ? slash + 1 : "MoonEngine");
    curl_global_init(CURL_GLOBAL_DEFAULT);
    pthread_t th;
    if (pthread_create(&th, NULL, update_thread, NULL) == 0)
        pthread_detach(th);
}
const char *app_update_status(void)
{
    return lup_state == LUP_IDLE ? NULL : lup_status;
}
void app_update_finish(void)
{
    if (lup_state == LUP_READY) sweep(1);
}
#else
/* Windows developer build: the updater is compiled only with MOON_UPDATE_FORCE. */
void app_update_start(int enabled) { (void)enabled; }
const char *app_update_status(void) { return NULL; }
void app_update_finish(void) {}
void app_update_begin(int auto_check) { (void)auto_check; }
int app_update_state(void) { return 0; }
int app_update_progress(void) { return 0; }
int app_update_available(char *ver, size_t n)
{
    if (ver && n)
        ver[0] = '\0';
    return 0;
}
int app_update_download(void) { return 0; }
int app_update_apply(void) { return 0; }
#endif
