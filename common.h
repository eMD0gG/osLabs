/*
 * common.h - общий код сервера и клиента протокола myprot.
 * Кроссплатформенность: Windows (Winsock2) / Linux / macOS (BSD-сокеты).
 * Сторонних библиотек нет, только libc и API операционной системы.
 *
 * Протокол myprot (поверх TCP):
 *   клиент -> сервер:  "MYPROT/1 GET <путь, percent-encoded> <смещение>\n"
 *   сервер -> клиент:  "OK <полный_размер> <смещение>\n" + (размер - смещение) байт файла
 *                  или "ERR <код> <текст>\n"
 * Смещение позволяет докачивать файл после обрыва связи.
 */
#ifndef MYPROT_COMMON_H
#define MYPROT_COMMON_H

#ifndef _WIN32
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#  endif
#  ifndef _FILE_OFFSET_BITS
#    define _FILE_OFFSET_BITS 64 /* 64-битные off_t: файлы > 2 ГБ на 32-битных системах */
#  endif
#else
#  ifndef _CRT_SECURE_NO_WARNINGS
#    define _CRT_SECURE_NO_WARNINGS
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <io.h>
#  ifdef _MSC_VER
#    pragma comment(lib, "ws2_32.lib")
#  endif
typedef SOCKET sock_t;
#  define SOCK_BAD INVALID_SOCKET
#  define sock_close closesocket
#else
#  include <unistd.h>
#  include <errno.h>
#  include <signal.h>
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#  include <netdb.h>
typedef int sock_t;
#  define SOCK_BAD (-1)
#  define sock_close close
#endif

#define DEFAULT_PORT 8080
#define PROTO_TAG    "MYPROT/1"
#define CHUNK        (256 * 1024)

/* ---------------------------------------------------------------- сеть */

static int net_init(void)
{
#ifdef _WIN32
    WSADATA d;
    return WSAStartup(MAKEWORD(2, 2), &d) == 0 ? 0 : -1;
#else
    signal(SIGPIPE, SIG_IGN); /* обрыв клиента не должен убивать сервер */
    return 0;
#endif
}

static void net_err(char *buf, size_t n)
{
#ifdef _WIN32
    DWORD e = (DWORD)WSAGetLastError();
    if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, e, 0, buf, (DWORD)n, NULL))
        snprintf(buf, n, "error %lu", (unsigned long)e);
#else
    snprintf(buf, n, "%s", strerror(errno));
#endif
}

static int net_interrupted(void)
{
#ifdef _WIN32
    return 0;
#else
    return errno == EINTR;
#endif
}

/* Отправить ровно n байт. 0 - успех, -1 - ошибка. */
static int send_all(sock_t s, const void *p, size_t n)
{
    const char *c = (const char *)p;
    while (n > 0) {
        int flags = 0;
        size_t part = n > (1u << 20) ? (1u << 20) : n;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        int k = (int)send(s, c, (int)part, flags);
        if (k < 0 && net_interrupted()) continue;
        if (k <= 0) return -1;
        c += k;
        n -= (size_t)k;
    }
    return 0;
}

/* Читает строку до '\n' побайтно (чтобы не "съесть" данные файла).
 * Возвращает длину строки или -1 (ошибка / обрыв / переполнение). */
static int recv_line(sock_t s, char *buf, size_t cap)
{
    size_t n = 0;
    for (;;) {
        char c;
        int k = (int)recv(s, &c, 1, 0);
        if (k < 0 && net_interrupted()) continue;
        if (k <= 0) return -1;
        if (c == '\n') {
            if (n && buf[n - 1] == '\r') n--;
            buf[n] = 0;
            return (int)n;
        }
        if (n + 1 >= cap) return -1;
        buf[n++] = c;
    }
}

static void set_timeouts(sock_t s, int rcv_ms, int snd_ms)
{
#ifdef _WIN32
    DWORD r = (DWORD)rcv_ms, w = (DWORD)snd_ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&r, sizeof r);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&w, sizeof w);
#else
    struct timeval r = { rcv_ms / 1000, (rcv_ms % 1000) * 1000 };
    struct timeval w = { snd_ms / 1000, (snd_ms % 1000) * 1000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &r, sizeof r);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &w, sizeof w);
#endif
}

/* ------------------------------------------------- percent-кодирование */

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 0 - успех, -1 - некорректная последовательность / не влезло / %00 */
static int pct_decode(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '%') {
            int h = hexval((unsigned char)in[1]);
            int l = h < 0 ? -1 : hexval((unsigned char)in[2]);
            if (h < 0 || l < 0) return -1;
            c = (unsigned char)(h * 16 + l);
            if (c == 0) return -1;
            in += 2;
        }
        if (n + 1 >= cap) return -1;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return 0;
}

static int pct_encode(const char *in, char *out, size_t cap, int keep_slash)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        int plain = isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' ||
                    (keep_slash && c == '/');
        if (n + (plain ? 1 : 3) + 1 > cap) return -1;
        if (plain) {
            out[n++] = (char)c;
        } else {
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    out[n] = 0;
    return 0;
}

static int ci_prefix(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
    return 1;
}

static void fmt_size(char *out, size_t cap, long long b)
{
    const char *u[] = { "Б", "КиБ", "МиБ", "ГиБ", "ТиБ" };
    double v = (double)b;
    int i = 0;
    while (v >= 1024.0 && i < 4) { v /= 1024.0; i++; }
    if (i == 0) snprintf(out, cap, "%lld %s", b, u[0]);
    else        snprintf(out, cap, "%.1f %s", v, u[i]);
}

/* ------------------------------- файлы (UTF-8 имена, 64-битные размеры) */

#ifdef _WIN32
static wchar_t *u8w(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w;
    if (n <= 0) return NULL;
    w = (wchar_t *)malloc((size_t)n * sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
#  define fseek64 _fseeki64
#else
#  define fseek64 fseeko
#endif

static FILE *fopen_u(const char *path, const char *mode)
{
#ifdef _WIN32
    wchar_t *w = u8w(path), *m = u8w(mode);
    FILE *f = NULL;
    if (w && m) f = _wfopen(w, m);
    free(w);
    free(m);
    return f;
#else
    return fopen(path, mode);
#endif
}

/* 0 - существует (обычный файл или каталог), иначе -1.
 * follow=0: символические ссылки считаются несуществующими (POSIX). */
static int stat_u(const char *p, int64_t *size, int *isdir, int follow)
{
#ifdef _WIN32
    struct _stat64 st;
    wchar_t *w = u8w(p);
    int r;
    (void)follow;
    if (!w) return -1;
    r = _wstat64(w, &st);
    free(w);
    if (r) return -1;
    if (!(st.st_mode & (_S_IFREG | _S_IFDIR))) return -1;
    if (size) *size = st.st_size;
    if (isdir) *isdir = (st.st_mode & _S_IFDIR) != 0;
    return 0;
#else
    struct stat st;
    if ((follow ? stat(p, &st) : lstat(p, &st)) != 0) return -1;
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return -1;
    if (size) *size = (int64_t)st.st_size;
    if (isdir) *isdir = S_ISDIR(st.st_mode) ? 1 : 0;
    return 0;
#endif
}

static int rename_u(const char *a, const char *b)
{
#ifdef _WIN32
    wchar_t *wa = u8w(a), *wb = u8w(b);
    int r = -1;
    if (wa && wb) r = _wrename(wa, wb);
    free(wa);
    free(wb);
    return r;
#else
    return rename(a, b);
#endif
}

static int remove_u(const char *a)
{
#ifdef _WIN32
    wchar_t *w = u8w(a);
    int r = -1;
    if (w) r = _wremove(w);
    free(w);
    return r;
#else
    return remove(a);
#endif
}

#endif /* MYPROT_COMMON_H */
