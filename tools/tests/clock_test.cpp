#include <cstdio>
#include <cstdint>
typedef int64_t i64;

static i64 days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    const i64 era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = (int)(y - era * 400);
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(i64 z, int* year, int* month, int* day)
{
    z += 719468;
    const i64 era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const i64 y = (i64)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    *year = (int)(y + (m <= 2));
    *month = (int)m;
    *day = (int)d;
}
struct T { int y, mo, d, h, mi, s; };
static T advance(T t, i64 add)
{
    i64 secs = days_from_civil(t.y, t.mo, t.d) * 86400 + t.h * 3600 + t.mi * 60 + t.s + add;
    i64 day = secs / 86400, rem = secs % 86400;
    if (rem < 0) { rem += 86400; --day; }
    T o{};
    civil_from_days(day, &o.y, &o.mo, &o.d);
    o.h = (int)(rem / 3600); o.mi = (int)((rem / 60) % 60); o.s = (int)(rem % 60);
    return o;
}
static int fails = 0;
static void expect(T in, i64 add, T want, const char* what)
{
    T got = advance(in, add);
    if (got.y != want.y || got.mo != want.mo || got.d != want.d ||
        got.h != want.h || got.mi != want.mi || got.s != want.s) {
        printf("FAIL %s: got %04d-%02d-%02d %02d:%02d:%02d\n", what,
               got.y, got.mo, got.d, got.h, got.mi, got.s);
        ++fails;
    }
}
int main()
{
    expect({2024,1,31,23,30,0}, 3600, {2024,2,1,0,30,0}, "jan31 + 1h");
    expect({2023,12,31,23,59,59}, 1, {2024,1,1,0,0,0}, "new year");
    expect({2024,2,28,23,0,0}, 7200, {2024,2,29,1,0,0}, "leap day");
    expect({2023,2,28,12,0,0}, 86400, {2023,3,1,12,0,0}, "non-leap march");
    expect({2024,12,31,23,0,0}, 7200, {2025,1,1,1,0,0}, "year rollover");
    expect({2024,3,1,0,30,0}, 0, {2024,3,1,0,30,0}, "identity");
    expect({2024,3,1,0,30,0}, -3600, {2024,2,29,23,30,0}, "negative (clock skew)");
    printf(fails ? "clock_test: %d failure(s)\n" : "clock_test: all ok\n", fails);
    return fails != 0;
}
