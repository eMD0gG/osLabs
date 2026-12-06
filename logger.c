#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void ring_log_init(RingLog *rl, const char *filename, size_t max_records) {
    rl->max_records = max_records;
    rl->total_written = 0;
    rl->fp = fopen(filename, "w+b");
}

static void format_log_line(char *out_buf, double temp) {
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[24];
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);

    char temp_buf[LOG_LINE_SIZE + 8];
    snprintf(temp_buf, sizeof(temp_buf), "%s : %+07.2f\n", time_str, temp);
    memcpy(out_buf, temp_buf, LOG_LINE_SIZE);
}

static void ring_log_write(RingLog *rl, double temp) {
    if (!rl->fp) return;

    char line[LOG_LINE_SIZE];
    format_log_line(line, temp);

    size_t index = rl->total_written % rl->max_records;
    fseek(rl->fp, (long)(index * LOG_LINE_SIZE), SEEK_SET);
    fwrite(line, 1, LOG_LINE_SIZE, rl->fp);
    fflush(rl->fp);

    rl->total_written++;
}

static void ring_log_finalize(RingLog *rl) {
    if (!rl->fp) return;

    if (rl->total_written <= rl->max_records) {
        fclose(rl->fp);
        rl->fp = NULL;
        return;
    }

    size_t cap = rl->max_records;
    size_t head = rl->total_written % cap;

    char *buf = malloc(cap * LOG_LINE_SIZE);
    if (!buf) {
        fclose(rl->fp);
        rl->fp = NULL;
        return;
    }

    rewind(rl->fp);
    size_t read_bytes = fread(buf, 1, cap * LOG_LINE_SIZE, rl->fp);

    if (read_bytes == cap * LOG_LINE_SIZE) {
        rewind(rl->fp);
        fwrite(buf + head * LOG_LINE_SIZE, 1, (cap - head) * LOG_LINE_SIZE, rl->fp);
        fwrite(buf, 1, head * LOG_LINE_SIZE, rl->fp);
        fflush(rl->fp);
    }

    fclose(rl->fp);
    rl->fp = NULL;
    free(buf);
}

void logger_init(TempLogger *logger) {
    ring_log_init(&logger->raw_log,    "measurements.log", RAW_MAX_RECORDS);
    ring_log_init(&logger->hourly_log, "hourly.log",       HOURLY_MAX_RECORDS);
    ring_log_init(&logger->daily_log,  "daily.log",        DAILY_MAX_RECORDS);

    logger->hourly_sum = 0.0;
    logger->hourly_count = 0;

    logger->daily_sum = 0.0;
    logger->daily_count = 0;
}

void logger_add_measurement(TempLogger *logger, double temp) {
    ring_log_write(&logger->raw_log, temp);

    logger->hourly_sum += temp;
    logger->hourly_count++;
    if (logger->hourly_count >= MEASUREMENTS_PER_HOUR) {
        double avg = logger->hourly_sum / (double)logger->hourly_count;
        ring_log_write(&logger->hourly_log, avg);
        printf("[HOURLY] Recorded average (%zu measurements): %+.2f\n", logger->hourly_count, avg);

        logger->hourly_sum = 0.0;
        logger->hourly_count = 0;
    }

    logger->daily_sum += temp;
    logger->daily_count++;
    if (logger->daily_count >= MEASUREMENTS_PER_DAY) {
        double avg = logger->daily_sum / (double)logger->daily_count;
        ring_log_write(&logger->daily_log, avg);
        printf("[DAILY]  Recorded average (%zu measurements): %+.2f\n", logger->daily_count, avg);

        logger->daily_sum = 0.0;
        logger->daily_count = 0;
    }
}

void logger_finalize(TempLogger *logger) {

    ring_log_finalize(&logger->raw_log);
    ring_log_finalize(&logger->hourly_log);
    ring_log_finalize(&logger->daily_log);

}