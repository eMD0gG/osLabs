#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>


#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>


typedef SOCKET Socket;

#define MY_INVALID_SOCKET INVALID_SOCKET

static inline int net_close(Socket sock) {
    return closesocket(sock);
}

static inline int net_init(void) {
    WSADATA wsaData;
    return WSAStartup(MAKEWORD(2, 2), &wsaData);
}

static inline void net_clean(void) {
    return WSACleanup();
}

static inline void net_perror(const char *msg) {
    fprintf(stderr, "%s: WSA error %d\n", msg, WSAGetLastError());
}

#else
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>


typedef int Socket;
#define MY_INVALID_SOCKET (-1)


static inline int net_close(Socket sock) {
    close(sock);
}

static inline int net_init(void) {
    signal(SIGPIPE, SIG_IGN);
    return 0;
}

static inline void net_clean(void) { }


static inline void net_perror(const char *msg) {
     perror(msg);
}
#endif

static inline int read_line(Socket c, char *buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char ch;
        if (recv(c, &ch, 1, 0) <= 0) return -1;
        if (ch == '\n') {
            if (n > 0 && buf[n - 1] == '\r') n--;
            buf[n] = '\0';
            return 0;
        }
        buf[n++] = ch;
    }
    return -1;
}


static inline int send_all(Socket s, const void *data, size_t len) {
    const char *p = (const char *) data;
    while (len > 0) {
        int chunk = len > (1 << 20) ? (1 << 20) : (int) len;
        int n = (int) send(s, p, chunk, 0);
        if (n <= 0) {
            return -1;
        }
        p += n;
        len -= (size_t) n;
    }
    return 0;
}


static inline int file_size(const char *path, uint64_t *size) {
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(path, &st) != 0 || !(st.st_mode & _S_IFREG)) return -1;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
#endif
    *size = (uint64_t) st.st_size;
    return 0;
}