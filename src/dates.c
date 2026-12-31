/* Factory: dates of the Gregorian calendar, in UTC. Leap seconds are left out,
 * as the clocks of all systems do.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "dates.h"

#define DAY 86400000

static int64_t floor_div(int64_t a, int64_t b) { return a / b - (a % b < 0); }

/* Days since 1970-01-01. Years are counted from March, so that the day that
 * leap years add comes last. */
static int64_t days_from(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2;
    int64_t era = floor_div(y, 400), of_era = y - era * 400, of_year = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

static bool leap(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

DateParts date_split(int64_t ms) {
    int64_t days = floor_div(ms, DAY), rest = ms - days * DAY, z = days + 719468, era = floor_div(z, 146097), of_era = z - era * 146097;
    int64_t year = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365;
    int64_t of_year = of_era - (365 * year + year / 4 - year / 100), month = (5 * of_year + 2) / 153;
    DateParts d = {.day = of_year - (153 * month + 2) / 5 + 1, .month = month < 10 ? month + 3 : month - 9};
    d.year = year + era * 400 + (d.month <= 2);
    d.hour = rest / 3600000;
    d.minute = rest / 60000 % 60;
    d.second = rest / 1000 % 60;
    d.millisecond = rest % 1000;
    return d;
}

bool date_join(const DateParts *d, int64_t *ms) {
    static const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (d->year < 1 || d->year > 9999 || d->month < 1 || d->month > 12 || d->day < 1) return false;
    if (d->day > lengths[d->month - 1] + (d->month == 2 && leap(d->year))) return false;
    if (d->hour < 0 || d->hour > 23 || d->minute < 0 || d->minute > 59 || d->second < 0 || d->second > 59 || d->millisecond < 0 || d->millisecond > 999) return false;
    *ms = days_from(d->year, d->month, d->day) * DAY + d->hour * 3600000 + d->minute * 60000 + d->second * 1000 + d->millisecond;
    return true;
}

int date_weekday(int64_t ms) {
    int64_t days = floor_div(ms, DAY) + 3; /* 1970-01-01 was a Thursday */
    return (int)(days - floor_div(days, 7) * 7) + 1;
}

void date_format(Buf *b, int64_t ms) {
    DateParts d = date_split(ms);
    buf_printf(b, "%04d-%02d-%02dT%02d:%02d:%02d", (int)d.year, (int)d.month, (int)d.day, (int)d.hour, (int)d.minute, (int)d.second);
    if (d.millisecond) buf_printf(b, ".%03d", (int)d.millisecond);
    buf_putc(b, 'Z');
}

static bool digits(const char **s, int n, int64_t *out) {
    *out = 0;
    for (int i = 0; i < n; i++, (*s)++) {
        if (**s < '0' || **s > '9') return false;
        *out = *out * 10 + (**s - '0');
    }
    return true;
}

static bool sign(const char **s, char c) { return **s == c && (*s)++; }

bool date_parse(const char *s, int64_t *ms) {
    DateParts d = {0};
    int64_t away = 0;
    if (!digits(&s, 4, &d.year) || !sign(&s, '-') || !digits(&s, 2, &d.month) || !sign(&s, '-') || !digits(&s, 2, &d.day)) return false;
    if (sign(&s, 'T') || sign(&s, ' ')) {
        if (!digits(&s, 2, &d.hour) || !sign(&s, ':') || !digits(&s, 2, &d.minute)) return false;
        if (sign(&s, ':')) {
            if (!digits(&s, 2, &d.second)) return false;
            if (sign(&s, '.')) {
                int n = 0;
                for (int64_t scale = 100; *s >= '0' && *s <= '9'; s++, n++, scale /= 10) d.millisecond += (*s - '0') * scale;
                if (!n) return false;
            }
        }
        if (*s == '+' || *s == '-') {
            int64_t way = *s++ == '-' ? 1 : -1, hours, minutes;
            if (!digits(&s, 2, &hours) || !sign(&s, ':') || !digits(&s, 2, &minutes) || hours > 23 || minutes > 59) return false;
            away = way * (hours * 60 + minutes) * 60000;
        } else {
            sign(&s, 'Z');
        }
    }
    if (*s || !date_join(&d, ms)) return false;
    *ms += away;
    return *ms >= DATE_FIRST && *ms <= DATE_LAST;
}
