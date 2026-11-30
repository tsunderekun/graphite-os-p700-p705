#include "format.h"
#include <cstdio>

const char *ru_plural(long n, const char *one, const char *few, const char *many) {
    long x = n < 0 ? -n : n;
    long last2 = x % 100, last = x % 10;
    if (last == 1 && last2 != 11) return one;
    if (last >= 2 && last <= 4 && (last2 < 12 || last2 > 14)) return few;
    return many;
}

std::string ru_count(long n, const char *one, const char *few, const char *many) {
    return std::to_string(n) + " " + ru_plural(n, one, few, many);
}

namespace {
const char *const months[] = {"января", "февраля", "марта", "апреля", "мая", "июня",
                              "июля", "августа", "сентября", "октября", "ноября", "декабря"};
const char *const short_months[] = {"янв", "фев", "мар", "апр", "мая", "июн",
                                    "июл", "авг", "сен", "окт", "ноя", "дек"};
}

std::string ru_datetime(std::time_t value) {
    std::tm tmv{};
    localtime_r(&value, &tmv);
    char out[48];
    int m = tmv.tm_mon >= 0 && tmv.tm_mon < 12 ? tmv.tm_mon : 0;
    std::snprintf(out, sizeof out, "%d %s, %02d:%02d", tmv.tm_mday, short_months[m], tmv.tm_hour, tmv.tm_min);
    return out;
}

std::string ru_date(std::time_t value) {
    std::tm tmv{};
    localtime_r(&value, &tmv);
    char out[48];
    int m = tmv.tm_mon >= 0 && tmv.tm_mon < 12 ? tmv.tm_mon : 0;
    std::snprintf(out, sizeof out, "%d %s", tmv.tm_mday, months[m]);
    return out;
}

std::string ru_date_short(std::time_t value) {
    std::tm tmv{};
    localtime_r(&value, &tmv);
    char out[48];
    int m = tmv.tm_mon >= 0 && tmv.tm_mon < 12 ? tmv.tm_mon : 0;
    std::snprintf(out, sizeof out, "%d %s", tmv.tm_mday, short_months[m]);
    return out;
}

std::string ru_decimal(double value, int decimals) {
    if (decimals < 0) decimals = 0;
    if (decimals > 8) decimals = 8;
    char fmt[16], out[96];
    std::snprintf(fmt, sizeof fmt, "%%.%df", decimals);
    std::snprintf(out, sizeof out, fmt, value);
    for (char *p = out; *p; ++p) if (*p == '.') *p = ',';
    return out;
}
