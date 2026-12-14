/*
 * client.c - клиент протокола myprot.
 *
 *   myprot_client [-o каталог] myprot://host[:порт]/data/file
 *   myprot_client --handler myprot://...    (режим обработчика ссылок из браузера:
 *                                            сохраняет в "Загрузки", ждёт Enter в конце)
 *
 * Файл пишется в <имя>.part и переименовывается по завершении. Если
 * загрузка оборвалась, повторный запуск докачает файл с места обрыва.
 */
#include "common.h"

typedef struct { char host[256]; char port[8]; char path[2048]; } url_t;

static int parse_url(const char *s, url_t *u)
{
    const char *p = s;
    size_t n;
    memset(u, 0, sizeof *u);
    if (!ci_prefix(p, "myprot://")) return -1;
    p += 9;
    if (*p == '[') {                         /* IPv6: [::1]:8080 */
        const char *e = strchr(p, ']');
        if (!e || (size_t)(e - p - 1) >= sizeof u->host) return -1;
        memcpy(u->host, p + 1, (size_t)(e - p - 1));
        p = e + 1;
    } else {
        n = strcspn(p, ":/?#");
        if (n == 0 || n >= sizeof u->host) return -1;
        memcpy(u->host, p, n);
        p += n;
    }
    if (*p == ':') {
        p++;
        n = strspn(p, "0123456789");
        if (n == 0 || n >= sizeof u->port) return -1;
        memcpy(u->port, p, n);
        p += n;
    } else {
        snprintf(u->port, sizeof u->port, "%d", DEFAULT_PORT);
    }
    if (*p != '/') return -1;
    n = strcspn(p, "?#");
    if (n >= sizeof u->path) return -1;
    memcpy(u->path, p, n);
    while (n > 1 && u->path[n - 1] == '/') u->path[--n] = 0;  /* браузеры любят дописывать '/' */
    return n > 1 ? 0 : -1;
}

static sock_t dial(const url_t *u)
{
    struct addrinfo hints, *res, *ai;
    int rc;
    char err[256];
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    rc = getaddrinfo(u->host, u->port, &hints, &res);
    if (rc != 0) {
#ifdef _WIN32
        fprintf(stderr, "Cannot resolve host %s (code %d)\n", u->host, rc);
#else
        fprintf(stderr, "Cannot resolve host %s: %s\n", u->host, gai_strerror(rc));
#endif
        return SOCK_BAD;
    }
    for (ai = res; ai; ai = ai->ai_next) {
        sock_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == SOCK_BAD) continue;
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0) { freeaddrinfo(res); return s; }
        sock_close(s);
    }
    freeaddrinfo(res);
    net_err(err, sizeof err);
    fprintf(stderr, "Cannot connect to %s:%s: %s\n", u->host, u->port, err);
    return SOCK_BAD;
}

static void sanitize_name(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; *in && n + 1 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        out[n++] = (c < 32 || strchr("\\/:*?\"<>|", c)) ? '_' : (char)c;
    }
    while (n && (out[n - 1] == '.' || out[n - 1] == ' ')) n--;
    out[n] = 0;
    if (n == 0 || !strcmp(out, ".") || !strcmp(out, ".."))
        snprintf(out, cap, "download.bin");
}

/* "name.ext" -> "name (1).ext" если файл уже существует */
static void unique_path(const char *dir, const char *name, char *out, size_t cap)
{
    const char *dot = strrchr(name, '.');
    int stem = (dot && dot != name) ? (int)(dot - name) : (int)strlen(name);
    const char *ext = (dot && dot != name) ? dot : "";
    int i;
    snprintf(out, cap, "%s/%s", dir, name);
    for (i = 1; i < 10000 && stat_u(out, NULL, NULL, 1) == 0; i++)
        snprintf(out, cap, "%s/%.*s (%d)%s", dir, stem, name, i, ext);
}

static void downloads_dir(char *out, size_t cap)
{
    char home[1024] = "", d[1100];
    int isdir = 0;
    snprintf(out, cap, ".");
#ifdef _WIN32
    {
        const wchar_t *w = _wgetenv(L"USERPROFILE");
        if (w) WideCharToMultiByte(CP_UTF8, 0, w, -1, home, sizeof home, NULL, NULL);
    }
#else
    {
        const char *h = getenv("HOME");
        if (h) snprintf(home, sizeof home, "%s", h);
    }
#endif
    if (!home[0]) return;
    snprintf(d, sizeof d, "%s/Downloads", home);
    if (stat_u(d, NULL, &isdir, 1) == 0 && isdir) snprintf(out, cap, "%s", d);
}

static int is_tty(void)
{
#ifdef _WIN32
    return _isatty(_fileno(stdout));
#else
    return isatty(1);
#endif
}

static void progress(long long done, long long total, double elapsed, long long start_bytes)
{
    char a[40], b[40], r[40];
    double speed = elapsed > 0 ? (double)(done - start_bytes) / elapsed : 0;
    fmt_size(a, sizeof a, done);
    fmt_size(b, sizeof b, total);
    fmt_size(r, sizeof r, (long long)speed);
    printf("\r%s / %s (%d%%)  %s/с        ", a, b, total ? (int)(done * 100 / total) : 100, r);
    fflush(stdout);
}

static int download(const url_t *u, const char *outdir)
{
    char dec[2048], enc[6200], name[256], part[1400], final_path[1500], req[6400], line[512];
    const char *slash;
    int attempt;

    if (pct_decode(u->path, dec, sizeof dec) != 0) { fprintf(stderr, "Bad URL encoding\n"); return 1; }
    if (pct_encode(dec, enc, sizeof enc, 1) != 0)  { fprintf(stderr, "URL too long\n"); return 1; }
    slash = strrchr(dec, '/');
    sanitize_name(slash ? slash + 1 : dec, name, sizeof name);
    snprintf(part, sizeof part, "%s/%s.part", outdir, name);

    for (attempt = 0; attempt < 2; attempt++) {
        int64_t have = 0;
        int isdir = 0, n;
        long long total = 0, start = 0, got_total, remaining;
        sock_t s;
        FILE *f;
        char *buf;
        time_t t0, last;
        int tty = is_tty();

        if (stat_u(part, &have, &isdir, 1) != 0 || isdir) have = 0;
        s = dial(u);
        if (s == SOCK_BAD) return 1;

        n = snprintf(req, sizeof req, PROTO_TAG " GET %s %lld\n", enc, (long long)have);
        if (send_all(s, req, (size_t)n) != 0 || recv_line(s, line, sizeof line) < 0) {
            fprintf(stderr, "Connection lost while sending request\n");
            sock_close(s);
            return 1;
        }
        if (strncmp(line, "ERR ", 4) == 0) {
            int code = atoi(line + 4);
            sock_close(s);
            if (code == 416 && have > 0) {      /* файл на сервере изменился - качаем заново */
                remove_u(part);
                continue;
            }
            fprintf(stderr, "Server error: %s\n", line + 4);
            return 1;
        }
        if (sscanf(line, "OK %lld %lld", &total, &start) != 2 || start != (long long)have ||
            total < start) {
            fprintf(stderr, "Bad server response: %s\n", line);
            sock_close(s);
            return 1;
        }

        f = fopen_u(part, have ? "ab" : "wb");
        buf = (char *)malloc(CHUNK);
        if (!f || !buf) {
            fprintf(stderr, "Cannot open %s for writing: %s\n", part, strerror(errno));
            if (f) fclose(f);
            free(buf);
            sock_close(s);
            return 1;
        }

        if (have) printf("Resuming from %lld bytes\n", (long long)have);
        printf("Downloading %s (%lld bytes)\n", name, total);
        got_total = start;
        remaining = total - start;
        t0 = last = time(NULL);
        while (remaining > 0) {
            size_t want = remaining > CHUNK ? CHUNK : (size_t)remaining;
            int k = (int)recv(s, buf, (int)want, 0);
            if (k < 0 && net_interrupted()) continue;
            if (k <= 0) break;
            if (fwrite(buf, 1, (size_t)k, f) != (size_t)k) {
                fprintf(stderr, "\nWrite error (disk full?)\n");
                fclose(f); free(buf); sock_close(s);
                return 1;
            }
            remaining -= k;
            got_total += k;
            if (tty && time(NULL) != last) {
                last = time(NULL);
                progress(got_total, total, difftime(last, t0), start);
            }
        }
        free(buf);
        sock_close(s);
        if (fclose(f) != 0) { fprintf(stderr, "\nWrite error on close\n"); return 1; }
        if (tty) progress(got_total, total, difftime(time(NULL), t0), start);
        printf("\n");

        if (remaining > 0) {
            fprintf(stderr, "Connection lost at %lld of %lld bytes. Run the same command again to resume.\n",
                    got_total, total);
            return 2;
        }
        unique_path(outdir, name, final_path, sizeof final_path);
        if (rename_u(part, final_path) != 0) {
            fprintf(stderr, "Cannot rename %s to %s\n", part, final_path);
            return 1;
        }
        printf("Saved: %s (%lld bytes)\n", final_path, total);
        return 0;
    }
    fprintf(stderr, "Download failed\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *url = NULL, *outdir = NULL;
    int handler = 0, rc, i;
    char dl[1100];
    url_t u;

#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--handler")) handler = 1;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) outdir = argv[++i];
        else if (!url) url = argv[i];
        else url = NULL, i = argc;  /* лишний аргумент -> usage */
    }
    if (!url) {
        fprintf(stderr, "Usage: %s [-o output_dir] [--handler] myprot://host[:port]/data/file\n", argv[0]);
        return 2;
    }
    if (net_init() != 0) { fprintf(stderr, "network init failed\n"); return 1; }
    if (parse_url(url, &u) != 0) {
        fprintf(stderr, "Bad URL: %s\n(expected myprot://host[:port]/path)\n", url);
        rc = 2;
    } else {
        if (!outdir) {
            if (handler) { downloads_dir(dl, sizeof dl); outdir = dl; }
            else outdir = ".";
        }
        rc = download(&u, outdir);
    }
    if (handler) {          /* окно консоли, открытое браузером, не должно исчезнуть сразу */
        printf("\nНажмите Enter для закрытия...");
        fflush(stdout);
        getchar();
    }
    return rc;
}
