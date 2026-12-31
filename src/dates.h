/* Factory: dates of the Gregorian calendar, in UTC.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_DATES_H
#define FACTORY_DATES_H

#include "util.h"

/* Years 1 to 9999, in milliseconds since 1970. */
#define DATE_FIRST (-62135596800000)
#define DATE_LAST 253402300799999

typedef struct {
    int64_t year, month, day, hour, minute, second, millisecond;
} DateParts;

DateParts date_split(int64_t ms);
/* False if there is no such date. */
bool date_join(const DateParts *d, int64_t *ms);
int date_weekday(int64_t ms); /* 1 for Monday to 7 for Sunday */
void date_format(Buf *b, int64_t ms);
/* 2026-12-31, or with a time: 2026-12-31T23:59, :59, .123 and then Z or +01:00. */
bool date_parse(const char *s, int64_t *ms);

#endif
