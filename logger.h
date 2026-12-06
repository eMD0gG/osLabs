#ifndef LOGGER_H
#define LOGGER_H

#include <stddef.h>
#include <stdio.h>

// Фиксированная длина одной строки в файле:
// "2026-12-07 05:46:00 : +022.45\n" -> ровно 30 байт
#define LOG_LINE_SIZE 30

// Сколько измерений составляют "час" и "день" (тестовые значения)
#define MEASUREMENTS_PER_HOUR 10   // В реальном ТЗ: 3600 (при 1 изм/сек)
#define MEASUREMENTS_PER_DAY  30   // В реальном ТЗ: 86400 (при 1 изм/сек)

// Лимиты строк в кольцевых лог-файлах
#define RAW_MAX_RECORDS       15   // В реальном ТЗ: 86400 (24 часа)
#define HOURLY_MAX_RECORDS    10   // В реальном ТЗ: 720 (30 дней)
#define DAILY_MAX_RECORDS     10   // В реальном ТЗ: 365 (год)

typedef struct {
    FILE *fp;
    size_t max_records;
    size_t total_written;
} RingLog;

typedef struct {
    RingLog raw_log;
    RingLog hourly_log;
    RingLog daily_log;

    double hourly_sum;
    size_t hourly_count;

    double daily_sum;
    size_t daily_count;
} TempLogger;

void logger_init(TempLogger *logger);
void logger_add_measurement(TempLogger *logger, double temp);
void logger_finalize(TempLogger *logger);

#endif