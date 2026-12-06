#ifndef SERIAL_H
#define SERIAL_H

#include <stddef.h>

#ifdef _WIN32
    #include <windows.h>
    typedef HANDLE serial_t;
    #define INVALID_SERIAL INVALID_HANDLE_VALUE
#else
    typedef int serial_t;
    #define INVALID_SERIAL (-1)
#endif

serial_t serial_open(const char *port_name);

int serial_read_line(serial_t port, char *buffer, size_t max_len);

void serial_close(serial_t port);

#endif