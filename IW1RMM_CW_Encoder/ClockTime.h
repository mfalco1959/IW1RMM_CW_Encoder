#pragma once
#include <cstdint>
#include <cstring>

namespace ClockTime {
inline bool leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
inline int monthDays(int y, int m) {
  constexpr int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  return m >= 1 && m <= 12 ? days[m-1] + (m == 2 && leap(y)) : 0;
}
inline bool epoch(int y, int m, int d, int h, int min, int sec, int64_t &out) {
  if (y < 2020 || y > 2099 || m < 1 || m > 12 || d < 1 || d > monthDays(y,m) ||
      h < 0 || h > 23 || min < 0 || min > 59 || sec < 0 || sec > 59) return false;
  int days = 0;
  for (int year=1970; year<y; ++year) days += 365 + leap(year);
  for (int month=1; month<m; ++month) days += monthDays(y,month);
  out = int64_t(days+d-1)*86400 + h*3600 + min*60 + sec;
  return true;
}
inline bool parse(const char *s, int64_t &out) {
  if (!s || std::strlen(s) != 14) return false;
  for (int i=0; i<14; ++i) if (s[i]<'0' || s[i]>'9') return false;
  auto n=[s](int start,int count) { int v=0; while(count--) v=v*10+s[start++]-'0'; return v; };
  return epoch(n(4,4),n(2,2),n(0,2),n(8,2),n(10,2),n(12,2),out);
}
inline bool europeanDst(int64_t utc, int year) {
  int64_t start=0,end=0;
  if (!epoch(year,3,31,1,0,0,start) || !epoch(year,10,31,1,0,0,end)) return false;
  start -= ((start/86400+4)%7)*86400;
  end -= ((end/86400+4)%7)*86400;
  return utc >= start && utc < end;
}
}
