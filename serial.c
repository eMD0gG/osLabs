#include "serial.h"
#include <stdio.h>
#include <string.h>

#ifndef _WIN32
    #include <fcntl.h>
    #include <unistd.h>
    #include <termios.h>
#endif

serial_t serial_open(const char *port_name) {
#ifdef _WIN32
    char full_name[64];
    snprintf(full_name, sizeof(full_name), "\\\\.\\%s", port_name);

    HANDLE hSerial = CreateFileA(full_name, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (hSerial == INVALID_HANDLE_VALUE) {
        return INVALID_SERIAL;
    }

    DCB dcb = {0};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(hSerial, &dcb)) {
        CloseHandle(hSerial);
        return INVALID_SERIAL;
    }

    dcb.BaudRate = CBR_9600;
    dcb.ByteSize = 8;
    dcb.StopBits = ONESTOPBIT;
    dcb.Parity   = NOPARITY;
    dcb.fBinary       = TRUE;
    dcb.fParity       = FALSE;
    dcb.fOutxCtsFlow  = FALSE;
    dcb.fOutxDsrFlow  = FALSE;
    dcb.fDtrControl   = DTR_CONTROL_ENABLE;
    dcb.fRtsControl   = RTS_CONTROL_ENABLE;
    dcb.fOutX         = FALSE;
    dcb.fInX          = FALSE;
    if (!SetCommState(hSerial, &dcb)) {
        CloseHandle(hSerial);
        return INVALID_SERIAL;
    }

    COMMTIMEOUTS timeouts = {0};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 1000;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    SetCommTimeouts(hSerial, &timeouts);

    return hSerial;
#else
    int fd = open(port_name, O_RDONLY | O_NOCTTY);
    if (fd < 0) {
        return INVALID_SERIAL;
    }

    struct termios tty;
    memset(&tty, 0, sizeof(tty));
    if (tcgetattr(fd, &tty) != 0) {
        close(fd);
        return INVALID_SERIAL;
    }

    cfmakeraw(&tty);
    cfsetispeed(&tty, B9600);
    cfsetospeed(&tty, B9600);
    tty.c_cflag |= (CLOCAL | CREAD);

    tty.c_cc[VMIN]  = 0;
    tty.c_cc[VTIME] = 10;

    if (tcsetattr(fd, TCSANOW, &tty) != 0) {
        close(fd);
        return INVALID_SERIAL;
    }

    return fd;
#endif
}

int serial_read_line(serial_t port, char *buffer, size_t max_len) {
    if (max_len == 0) return -1;
    size_t pos = 0;
    char ch;

    while (pos < max_len - 1) {
#ifdef _WIN32
        DWORD bytes_read = 0;
        if (!ReadFile(port, &ch, 1, &bytes_read, NULL)) {
            return -1;
        }
#else
        ssize_t bytes_read = read(port, &ch, 1);
        if (bytes_read < 0) {
            return -1;
        }
#endif
        if (bytes_read == 0) {
            if (pos == 0) return 0;
            continue;
        }

        if (ch == '\n') {
            break;
        }
        if (ch != '\r') {
            buffer[pos++] = ch;
        }
    }

    buffer[pos] = '\0';
    return (int)pos;
}

void serial_close(serial_t port) {
#ifdef _WIN32
    if (port != INVALID_SERIAL) CloseHandle(port);
#else
    if (port >= 0) close(port);
#endif
}