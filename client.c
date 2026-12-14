#include "net.h"
#include <stdlib.h>
#include <string.h>


int main(int argc, char **argv) {

    if (argc < 2) {
        printf("usage: %s myprot://127.0.0.1/data/file.blob\n", argv[0]);
        return 1;
    }

    const char *prefix = "myprot://";
    if (strncmp(argv[1], prefix, strlen(prefix)) != 0) {
        printf("bad url\n");
        return 1;
    }
    const char *host = argv[1] + strlen(prefix);
    const char *path = strchr(host, '/');
    if (!path) {
        printf("bad url: no path\n");
        return 1;
    }
    char ip[64];
    size_t ip_len = (size_t) (path - host);
    if (ip_len == 0 || ip_len >= sizeof ip) {
        printf("bad url: bad address\n");
        return 1;
    }
    memcpy(ip, host, ip_len);
    ip[ip_len] = '\0';

    const char *out_name = strrchr(path, '/') + 1;

    if (net_init() != 0) return 1;

    Socket sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == MY_INVALID_SOCKET) {
        net_perror("socket");
        return 1;
    }

    struct sockaddr_in addr = { 0 };

    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
        printf("bad ip: %s\n", ip);
        return 1;
    }

    if (connect(sock, (struct sockaddr *) &addr, sizeof addr) != 0) {
        net_perror("connect");
        return 1;
    }

    char req[4096 + 8];
    int req_len = snprintf(req, sizeof req, "GET %s\n", path);
    if (send_all(sock, req, (size_t) req_len) != 0) {
        printf("send failed\n");
        return 1;
    }

    char line[256];
    if (read_line(sock, line, sizeof line) != 0) {
        printf("no response\n");
        return 1;
    }

    if (strncmp(line, "OK ", 3) != 0) {
        printf("server: %s\n", line);
        net_close(sock);
        return 1;
    }

    uint64_t size = strtoull(line + 3, NULL, 10);

    char full[1024];
    #ifdef _WIN32
        const char *home = getenv("USERPROFILE");
        if (home) {
            snprintf(full, sizeof full, "%s\\Downloads\\%s", home, out_name);
        } else {
            snprintf(full, sizeof full, "%s", out_name);
        }
    #else
        const char *home = getenv("HOME");
        if (home) {
            snprintf(full, sizeof full, "%s/Downloads/%s", home, out_name);
        } else {
            snprintf(full, sizeof full, "%s", out_name);
        }
    #endif

    FILE *f = fopen(full, "wb");
    if (!f) {
        printf("cannot open: %s\n", full);
        net_close(sock);
        return 1;
    }

    static char buf[64 * 1024];
    uint64_t left = size;

    while (left > 0) {
        int want = left > sizeof buf ? (int) sizeof buf : (int) left;
        int got = (int) recv(sock, buf, want, 0);
        if (got <= 0) {
            break;
        }
        fwrite(buf, 1, (size_t) got, f);
        left -= (uint64_t) got;
    }

    fclose(f);
    net_close(sock);
    net_clean();

    if (left != 0) {
        printf("incomplete: %llu of %llu bytes\n",
               (unsigned long long) (size - left), (unsigned long long) size);
        return 1;
    }
    printf("saved '%s', %llu bytes\n", out_name, (unsigned long long) size);
    return 0;
}