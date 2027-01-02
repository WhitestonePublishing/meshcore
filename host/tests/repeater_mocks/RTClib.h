#pragma once
#include <time.h>
struct DateTime {
  tm t;
  DateTime(uint32_t s) { time_t x = s; t = *gmtime(&x); }
  int hour() const { return t.tm_hour; } int minute() const { return t.tm_min; } int second() const { return t.tm_sec; }
  int day() const { return t.tm_mday; } int month() const { return t.tm_mon + 1; } int year() const { return t.tm_year + 1900; }
};
