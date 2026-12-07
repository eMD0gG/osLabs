#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include "serial.h"
#include "logger.h"

static volatile sig_atomic_t keep_running = 1;

static void handle_sigint(int sig) {
    (void)sig;
    keep_running = 0;
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        printf("Usage: %s <port_name>\n", argv[0]);
        return 1;
    }

    signal(SIGINT, handle_sigint);

    serial_t port = serial_open(argv[1]);
    if (port == INVALID_SERIAL) {
        printf("Error: failed to open port %s\n", argv[1]);
        return 1;
    }

    TempLogger logger;
    logger_init(&logger);

    printf("Monitoring started on port %s. Press Ctrl+C to stop.\n", argv[1]);

    char line[128];
    while (keep_running) {
        int len = serial_read_line(port, line, sizeof(line));
        if (len > 0) {
            char *endptr;
            double temp = strtod(line, &endptr);
            if (endptr != line) {
                printf("Temperature: %+.2f\n", temp);
                logger_add_measurement(&logger, temp);
            }
        } else if (len < 0) {
            if (keep_running) {
                printf("Error reading from port!\n");
            }
            break;
        }
    }

    logger_finalize(&logger);
    serial_close(port);
    return 0;
}