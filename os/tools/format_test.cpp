#include "format.h"
#include <cassert>
#include <cstdlib>
#include <ctime>
#include <string>

static std::time_t date(int year, int month, int day, int hour = 14, int minute = 32) {
    std::tm t{}; t.tm_year = year - 1900; t.tm_mon = month - 1; t.tm_mday = day;
    t.tm_hour = hour; t.tm_min = minute; t.tm_isdst = -1; return std::mktime(&t);
}
int main() {
    setenv("TZ", "UTC", 1); tzset();
    const long ns[] = {0,1,2,4,5,11,14,21,22,25,101};
    const char *const forms[][3] = {{"трек","трека","треков"}, {"альбом","альбома","альбомов"}, {"заметка","заметки","заметок"}};
    const char *const expected[][11] = {{"треков","трек","трека","трека","треков","треков","треков","трек","трека","треков","трек"},
        {"альбомов","альбом","альбома","альбома","альбомов","альбомов","альбомов","альбом","альбома","альбомов","альбом"},
        {"заметок","заметка","заметки","заметки","заметок","заметок","заметок","заметка","заметки","заметок","заметка"}};
    for (int f=0; f<3; ++f) for (int i=0; i<11; ++i) {
        assert(std::string(ru_plural(ns[i], forms[f][0], forms[f][1], forms[f][2])) == expected[f][i]);
        assert(ru_count(ns[i], forms[f][0], forms[f][1], forms[f][2]) == std::to_string(ns[i]) + " " + expected[f][i]);
    }
    assert(ru_datetime(date(2026,12,25)) == "25 дек, 14:32");
    assert(ru_date(date(2026,5,25)) == "25 мая");
    assert(ru_date_short(date(2026,11,25)) == "25 ноя");
    assert(ru_decimal(4.3) == "4,3");
}
