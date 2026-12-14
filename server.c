#include "net.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

static int path_is_safe(const char *p) {
    if (p[0] != '/') {
        return 0;
    }
    if (strstr(p, "..")) {
        return 0;
    }
    for (; *p; p++) {
        if (*p == '\\' || *p == ':') {
            return 0;
        }
    }
    return 1;
}

static int send_ok(Socket c, uint64_t size) {
    char msg[64];
    int n = snprintf(msg, sizeof msg, "OK %llu\n", (unsigned long long) size);
    return send_all(c, msg, (size_t) n);
}

static int send_err(Socket c, const char *reason) {
    char msg[64];
    int n = snprintf(msg, sizeof msg, "ERR %s\n", reason);
    return send_all(c, msg, (size_t) n);
}

static int name_is_simple(const char *s) {
    if (*s == '\0') {
        return 0;
    }
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' ||
            ch == '<' || ch == '>' || ch == '"' || ch == '&') {
            return 0;
        }
    }
    return 1;
}

static void add_link(Socket c, const char *root, const char *host, const char *name) {
    if (name[0] == '.' || !name_is_simple(name)) {
        return;
    }
    char full[4096 + 1024];
    snprintf(full, sizeof full, "%s/data/%s", root, name);

    uint64_t size;
    if (file_size(full, &size) != 0) {
        return;
    }

    char html[2048];
    int n = snprintf(html, sizeof html,
                     "<li><a href=\"myprot://%s/data/%s\">%s</a> (%llu bytes)</li>\n",
                     host, name, name, (unsigned long long) size);
    if (n > 0 && (size_t) n < sizeof html) {
        send_all(c, html, (size_t) n);
    }
}

static void send_index(Socket c, const char *root, const char *host) {
    const char *head =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Connection: close\r\n"
        "\r\n"
        "<!DOCTYPE html>\n"
        "<html><head><meta charset=\"utf-8\"><title>Files</title></head>\n"
        "<body><h1>Files in /data</h1>\n<ul>\n";
    send_all(c, head, strlen(head));

    char dir[4096];
#ifdef _WIN32
    snprintf(dir, sizeof dir, "%s/data/*", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(dir, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            add_link(c, root, host, fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    snprintf(dir, sizeof dir, "%s/data", root);
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            add_link(c, root, host, e->d_name);
        }
        closedir(d);
    }
#endif

    const char *tail = "</ul>\n</body></html>\n";
    send_all(c, tail, strlen(tail));
}

static void handle_http(Socket c, char *line, const char *root) {
    char host[256] = "127.0.0.1";
    char hdr[8192];
    while (read_line(c, hdr, sizeof hdr) == 0 && hdr[0] != '\0') {
        if (strncmp(hdr, "Host: ", 6) == 0) {
            char *value = hdr + 6;
            char *colon = strchr(value, ':');
            if (colon) {
                *colon = '\0';
            }
            if (strcmp(value, "localhost") == 0) {
                value = "127.0.0.1";
            }
            if (name_is_simple(value) && strlen(value) < sizeof host) {
                strcpy(host, value);
            }
        }
    }

    char *space = strrchr(line, ' ');
    *space = '\0';
    const char *path = line + 4;

    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        printf("http: index for %s\n", host);
        send_index(c, root, host);
    } else {
        printf("http: 404 %s\n", path);
        const char *msg = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(c, msg, strlen(msg));
    }
}

int main(void) {
    if (net_init() != 0) return 1;

    Socket srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == MY_INVALID_SOCKET) {
        net_perror("socket");
        return 1;
    }
    int opt = 1;

    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *) &opt, sizeof opt);

    struct sockaddr_in addr = { 0 };

    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(srv, (struct sockaddr *) &addr, sizeof addr) != 0) {
        net_perror("bind");
        return 1;
    }

    if (listen(srv, 15) != 0) {
        net_perror("listen");
        return 1;
    }

    const char *root = ".";
    while (1) {
        Socket client = accept(srv, NULL, NULL);
        if (client == MY_INVALID_SOCKET) {
            net_perror("accept");
            continue;
        }
        char line[4096];
        if (read_line(client, line, sizeof line) != 0) {
            net_close(client);
            continue;
        }

        if (strncmp(line, "GET ", 4) == 0 && strstr(line, " HTTP/1.") != NULL) {
            handle_http(client, line, root);
            net_close(client);
            continue;
        }

        if (strncmp(line, "GET ", 4) != 0 || !path_is_safe(line + 4)) {
            printf("bad request: '%s'\n", line);
            send_err(client, "BAD_REQUEST");
            net_close(client);
            continue;
        }

        const char *path = line + 4;
        printf("path '%s'\n", path);

        char full[4096 + 1024];
        snprintf(full, sizeof full, "%s%s", root, path);

        uint64_t size;
        if (file_size(full, &size) != 0) {
            printf("not found: %s\n", full);
            send_err(client, "NOT_FOUND");
            net_close(client);
            continue;
        }

        FILE *f = fopen(full, "rb");
        if (!f) {
            printf("cannot open: %s\n", full);
            send_err(client, "NOT_FOUND");
            net_close(client);
            continue;
        }
        printf("file: %s, %llu bytes\n", full, (unsigned long long) size);
        send_ok(client, size);

        static char buf[64 * 1024];
        uint64_t left = size;
        int ok = 1;

        while (left > 0) {
            size_t want = left > sizeof buf ? sizeof buf : (size_t) left;
            size_t got = fread(buf, 1, want, f);
            if (got == 0) { ok = 0; break; }
            if (send_all(client, buf, got) != 0) { ok = 0; break; }
            left -= got;
        }
        printf(ok ? "done: %s\n" : "aborted: %s\n", full);

        fclose(f);
        net_close(client);
    }
    net_close(srv);

    net_clean();

    return 0;
}