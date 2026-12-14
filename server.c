/*
 * server.c - сервер протокола myprot + HTTP-индекс со ссылками myprot://
 *
 * Один TCP-порт обслуживает оба протокола: по первой строке запроса
 * определяется, что пришло - "MYPROT/1 GET ..." или HTTP "GET ...".
 *
 * Запуск:  myprot_server [-p порт] [-d корневой_каталог]
 * Раздаются только файлы из <корневой_каталог>/data (включая подкаталоги).
 */
#include "common.h"

#ifdef _WIN32
#  include <process.h>
#  define THREAD_RET  unsigned __stdcall
#  define THREAD_DONE return 0
#else
#  include <pthread.h>
#  include <dirent.h>
#  define THREAD_RET  void *
#  define THREAD_DONE return NULL
#endif

static char g_root[1024] = ".";
static int  g_port = DEFAULT_PORT;

/* ------------------------------------------------ динамическая строка */

typedef struct { char *p; size_t n, cap; int err; } sbuf;

static void sb_add(sbuf *b, const char *s, size_t len)
{
    if (b->err) return;
    if (b->n + len + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        char *q;
        while (c < b->n + len + 1) c *= 2;
        q = (char *)realloc(b->p, c);
        if (!q) { b->err = 1; return; }
        b->p = q;
        b->cap = c;
    }
    memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = 0;
}
static void sb_adds(sbuf *b, const char *s) { sb_add(b, s, strlen(s)); }

static void sb_esc(sbuf *b, const char *s)
{
    for (; *s; s++) {
        switch (*s) {
        case '&': sb_adds(b, "&amp;");  break;
        case '<': sb_adds(b, "&lt;");   break;
        case '>': sb_adds(b, "&gt;");   break;
        case '"': sb_adds(b, "&quot;"); break;
        default:  sb_add(b, s, 1);
        }
    }
}

/* ------------------------------------------- список файлов в /data */

typedef struct { char name[1024]; int64_t size; } entry;
typedef struct { entry *v; size_t n, cap; } entries;

static void scan_dir(const char *dir, const char *rel, int depth, entries *e);

static void visit(const char *dir, const char *rel, const char *name,
                  int isdir, int64_t size, int depth, entries *e)
{
    char nrel[1024];
    int k = rel[0] ? snprintf(nrel, sizeof nrel, "%s/%s", rel, name)
                   : snprintf(nrel, sizeof nrel, "%s", name);
    if (k < 0 || (size_t)k >= sizeof nrel) return;
    if (isdir) {
        char ndir[2048];
        if (depth < 8 && snprintf(ndir, sizeof ndir, "%s/%s", dir, name) < (int)sizeof ndir)
            scan_dir(ndir, nrel, depth + 1, e);
        return;
    }
    if (e->n == e->cap) {
        size_t c = e->cap ? e->cap * 2 : 64;
        entry *q = (entry *)realloc(e->v, c * sizeof *q);
        if (!q) return;
        e->v = q;
        e->cap = c;
    }
    memcpy(e->v[e->n].name, nrel, (size_t)k + 1);
    e->v[e->n].size = size;
    e->n++;
}

#ifdef _WIN32
static void scan_dir(const char *dir, const char *rel, int depth, entries *e)
{
    char pat[2100];
    wchar_t *w;
    WIN32_FIND_DATAW fd;
    HANDLE h;
    snprintf(pat, sizeof pat, "%s/*", dir);
    w = u8w(pat);
    if (!w) return;
    h = FindFirstFileW(w, &fd);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char name[512];
        if (fd.cFileName[0] == L'.') continue;                  /* ., .., скрытые */
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (!WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL))
            continue;
        visit(dir, rel, name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
              ((int64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow, depth, e);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
#else
static void scan_dir(const char *dir, const char *rel, int depth, entries *e)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        char full[2200];
        struct stat st;
        if (de->d_name[0] == '.') continue;
        if (snprintf(full, sizeof full, "%s/%s", dir, de->d_name) >= (int)sizeof full) continue;
        if (lstat(full, &st) != 0) continue;                     /* ссылки пропускаем */
        if (S_ISDIR(st.st_mode))      visit(dir, rel, de->d_name, 1, 0, depth, e);
        else if (S_ISREG(st.st_mode)) visit(dir, rel, de->d_name, 0, (int64_t)st.st_size, depth, e);
    }
    closedir(d);
}
#endif

static int cmp_entry(const void *a, const void *b)
{
    return strcmp(((const entry *)a)->name, ((const entry *)b)->name);
}

/* -------------------------------------------------------------- HTTP */

static void http_reply(sock_t s, int code, const char *status, const char *ctype,
                       const char *body, size_t len)
{
    char h[256];
    int n = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %llu\r\n"
                     "Connection: close\r\n\r\n",
                     code, status, ctype, (unsigned long long)len);
    if (send_all(s, h, (size_t)n) == 0 && len) send_all(s, body, len);
}

static void send_index(sock_t s, const char *host_hdr)
{
    entries e = { 0 };
    char dir[1100], host[300], enc[3300], sz[64];
    sbuf b = { 0 };
    size_t i, hl = strlen(host_hdr), ok = hl > 0 && hl < 256;
    const char *colon;

    /* Host попадает в HTML - допускаем только безопасные символы */
    for (i = 0; ok && i < hl; i++) {
        char c = host_hdr[i];
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == ':' || c == '[' || c == ']'))
            ok = 0;
    }
    if (!ok) snprintf(host, sizeof host, "127.0.0.1:%d", g_port);
    else     snprintf(host, sizeof host, "%s", host_hdr);
    colon = strrchr(host, ':');
    if (!colon || strchr(colon, ']')) {  /* порт в Host не указан - добавим наш */
        size_t l = strlen(host);
        snprintf(host + l, sizeof host - l, ":%d", g_port);
    }

    snprintf(dir, sizeof dir, "%s/data", g_root);
    scan_dir(dir, "", 0, &e);
    qsort(e.v, e.n, sizeof(entry), cmp_entry);

    sb_adds(&b, "<!DOCTYPE html>\n<html lang=\"ru\"><head><meta charset=\"utf-8\">\n"
                "<title>Файлы /data</title></head><body>\n<h1>Файлы в /data</h1>\n");
    if (e.n == 0) {
        sb_adds(&b, "<p>Каталог пуст.</p>\n");
    } else {
        sb_adds(&b, "<ul>\n");
        for (i = 0; i < e.n; i++) {
            if (pct_encode(e.v[i].name, enc, sizeof enc, 1) != 0) continue;
            fmt_size(sz, sizeof sz, (long long)e.v[i].size);
            sb_adds(&b, "<li><a href=\"myprot://");
            sb_adds(&b, host);
            sb_adds(&b, "/data/");
            sb_adds(&b, enc);
            sb_adds(&b, "\">");
            sb_esc(&b, e.v[i].name);
            sb_adds(&b, "</a> &mdash; ");
            sb_adds(&b, sz);
            sb_adds(&b, "</li>\n");
        }
        sb_adds(&b, "</ul>\n");
    }
    sb_adds(&b, "<p><small>Для загрузки необходим клиент myprot, "
                "зарегистрированный как обработчик ссылок myprot://</small></p>\n"
                "</body></html>\n");
    if (b.err) http_reply(s, 500, "Internal Server Error", "text/plain", "out of memory\n", 14);
    else       http_reply(s, 200, "OK", "text/html; charset=utf-8", b.p, b.n);
    free(b.p);
    free(e.v);
}

static void serve_http(sock_t s, const char *rest, const char *peer)
{
    char path[1024], line[4096], host[300] = "";
    char *q;
    int hdrs = 0;
    if (sscanf(rest, "%1000s", path) != 1) path[0] = 0;
    q = strpbrk(path, "?#");
    if (q) *q = 0;
    /* дочитываем заголовки, нужен только Host */
    while (hdrs++ < 100) {
        int n = recv_line(s, line, sizeof line);
        if (n < 0) return;
        if (n == 0) break;
        if (ci_prefix(line, "host:")) {
            const char *v = line + 5;
            while (*v == ' ' || *v == '\t') v++;
            snprintf(host, sizeof host, "%s", v);
        }
    }
    printf("[%s] HTTP GET %s\n", peer, path);
    fflush(stdout);
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)
        send_index(s, host);
    else
        http_reply(s, 404, "Not Found", "text/plain; charset=utf-8", "404 Not Found\n", 14);
}

/* ------------------------------------------------------------ myprot */

static void proto_err(sock_t s, int code, const char *text)
{
    char m[160];
    int n = snprintf(m, sizeof m, "ERR %d %s\n", code, text);
    send_all(s, m, (size_t)n);
}

/* Преобразует URL-путь в путь на диске. Возвращает 0 или код ошибки. */
static int resolve_path(const char *url_path, char *out, size_t cap)
{
    const char *p;
    if (strncmp(url_path, "/data/", 6) != 0 || url_path[6] == 0) return 403;
    for (p = url_path; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || c == '\\' || c == ':') return 403;
    }
    /* запрещаем сегменты "." и ".." - выход из /data невозможен */
    for (p = url_path; *p;) {
        const char *e = strchr(p + 1, '/');
        size_t l = e ? (size_t)(e - p) - 1 : strlen(p + 1);
        const char *seg = p + 1;
        if ((l == 1 && seg[0] == '.') || (l == 2 && seg[0] == '.' && seg[1] == '.')) return 403;
        if (!e) break;
        p = e;
    }
    if (snprintf(out, cap, "%s%s", g_root, url_path) >= (int)cap) return 400;
    return 0;
}

static void serve_myprot(sock_t s, const char *rest, const char *peer)
{
    char raw[2048], dec[2048], disk[3200];
    long long off = 0, size = 0, sent = 0;
    int64_t sz = 0;
    int isdir = 0, rc, n;
    FILE *f;
    char *buf, hdr[96];

    n = sscanf(rest, "%2000s %lld", raw, &off);
    if (n < 1 || off < 0 || pct_decode(raw, dec, sizeof dec) != 0) {
        proto_err(s, 400, "bad request");
        return;
    }
    rc = resolve_path(dec, disk, sizeof disk);
    if (rc) { proto_err(s, rc, rc == 403 ? "forbidden" : "bad request"); return; }
    if (stat_u(disk, &sz, &isdir, 0) != 0 || isdir || !(f = fopen_u(disk, "rb"))) {
        printf("[%s] myprot GET %s -> 404\n", peer, dec);
        fflush(stdout);
        proto_err(s, 404, "not found");
        return;
    }
    size = (long long)sz;
    if (off > size) { fclose(f); proto_err(s, 416, "offset beyond end of file"); return; }
    if (fseek64(f, (int64_t)off, SEEK_SET) != 0) { fclose(f); proto_err(s, 500, "seek failed"); return; }
    buf = (char *)malloc(CHUNK);
    if (!buf) { fclose(f); proto_err(s, 500, "out of memory"); return; }

    printf("[%s] myprot GET %s from %lld (size %lld)\n", peer, dec, off, size);
    fflush(stdout);
    n = snprintf(hdr, sizeof hdr, "OK %lld %lld\n", size, off);
    if (send_all(s, hdr, (size_t)n) == 0) {
        long long left = size - off;
        while (left > 0) {
            size_t want = left > CHUNK ? CHUNK : (size_t)left;
            size_t got = fread(buf, 1, want, f);
            if (got == 0) break;                     /* файл усох во время передачи */
            if (send_all(s, buf, got) != 0) break;   /* клиент отключился */
            left -= (long long)got;
            sent += (long long)got;
        }
        printf("[%s] %s: sent %lld bytes%s\n", peer, dec, sent,
               left == 0 ? "" : " (interrupted)");
        fflush(stdout);
    }
    free(buf);
    fclose(f);
}

/* --------------------------------------------------------- соединения */

typedef struct { sock_t s; char peer[80]; } conn_t;

static THREAD_RET conn_thread(void *arg)
{
    conn_t *c = (conn_t *)arg;
    char line[4096];
    set_timeouts(c->s, 15000, 120000);  /* запрос должен прийти за 15 с; зависшая отправка - 120 с */
    if (recv_line(c->s, line, sizeof line) >= 0) {
        if (strncmp(line, PROTO_TAG " GET ", strlen(PROTO_TAG) + 5) == 0)
            serve_myprot(c->s, line + strlen(PROTO_TAG) + 5, c->peer);
        else if (strncmp(line, "GET ", 4) == 0)
            serve_http(c->s, line + 4, c->peer);
        else
            proto_err(c->s, 400, "unknown protocol");
    }
    shutdown(c->s, 1); /* SHUT_WR / SD_SEND */
    sock_close(c->s);
    free(c);
    THREAD_DONE;
}

static sock_t make_listener(int port)
{
    sock_t ls = socket(AF_INET6, SOCK_STREAM, 0);
    int one = 1, zero = 0;
    if (ls != SOCK_BAD) {                       /* двойной стек IPv4+IPv6 */
        struct sockaddr_in6 a;
        memset(&a, 0, sizeof a);
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_port = htons((unsigned short)port);
        setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&zero, sizeof zero);
#ifndef _WIN32
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
        if (bind(ls, (struct sockaddr *)&a, sizeof a) == 0) return ls;
        sock_close(ls);
    }
    ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls != SOCK_BAD) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons((unsigned short)port);
#ifndef _WIN32
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
        if (bind(ls, (struct sockaddr *)&a, sizeof a) == 0) return ls;
        sock_close(ls);
    }
    (void)one;
    return SOCK_BAD;
}

int main(int argc, char **argv)
{
    sock_t ls;
    int i;
    char err[256];

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) snprintf(g_root, sizeof g_root, "%s", argv[++i]);
        else { fprintf(stderr, "Usage: %s [-p port] [-d root_dir]\n", argv[0]); return 2; }
    }
    if (g_port < 1 || g_port > 65535) { fprintf(stderr, "bad port\n"); return 2; }
    {   /* убираем завершающие слэши, чтобы не получить "//data" */
        size_t l = strlen(g_root);
        while (l > 1 && (g_root[l - 1] == '/' || g_root[l - 1] == '\\')) g_root[--l] = 0;
    }
    if (net_init() != 0) { fprintf(stderr, "network init failed\n"); return 1; }
    ls = make_listener(g_port);
    if (ls == SOCK_BAD) { net_err(err, sizeof err); fprintf(stderr, "bind failed: %s\n", err); return 1; }
    if (listen(ls, 128) != 0) { net_err(err, sizeof err); fprintf(stderr, "listen failed: %s\n", err); return 1; }

    printf("myprot server: port %d, files from %s/data\n", g_port, g_root);
    printf("  index:  http://127.0.0.1:%d/index.html\n", g_port);
    printf("  myprot: myprot://127.0.0.1:%d/data/<file>\n", g_port);
    fflush(stdout);

    for (;;) {
        struct sockaddr_storage ss;
        socklen_t sl = sizeof ss;
        sock_t cs = accept(ls, (struct sockaddr *)&ss, &sl);
        conn_t *c;
        if (cs == SOCK_BAD) { if (net_interrupted()) continue; continue; }
        c = (conn_t *)calloc(1, sizeof *c);
        if (!c) { sock_close(cs); continue; }
        c->s = cs;
        if (getnameinfo((struct sockaddr *)&ss, sl, c->peer, sizeof c->peer, NULL, 0, NI_NUMERICHOST) != 0)
            snprintf(c->peer, sizeof c->peer, "?");
#ifdef _WIN32
        {
            uintptr_t th = _beginthreadex(NULL, 0, conn_thread, c, 0, NULL);
            if (!th) { sock_close(cs); free(c); }
            else CloseHandle((HANDLE)th);
        }
#else
        {
            pthread_t t;
            pthread_attr_t at;
            pthread_attr_init(&at);
            pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
            if (pthread_create(&t, &at, conn_thread, c) != 0) { sock_close(cs); free(c); }
            pthread_attr_destroy(&at);
        }
#endif
    }
}
