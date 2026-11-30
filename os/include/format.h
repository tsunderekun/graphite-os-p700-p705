#pragma once
#include <ctime>
#include <string>

const char *ru_plural(long n, const char *one, const char *few, const char *many);
std::string ru_count(long n, const char *one, const char *few, const char *many);
std::string ru_datetime(std::time_t value);
std::string ru_date(std::time_t value);
std::string ru_date_short(std::time_t value);   // "25 ноя" (no year, no time)
std::string ru_decimal(double value, int decimals = 1);
