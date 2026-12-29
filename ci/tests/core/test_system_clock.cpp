#include "core/system_clock.h"
#include <cstdio>

int main() {
    using Clock = SystemClock;
    int offset = 0;
    time_t utc = 0;
    int failed = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) {
            std::printf("FAIL: %s\n", name);
            ++failed;
        }
    };
    check(Clock::parseUtc("1970-01-01T00:00:00Z", utc) && utc == 0, "epoch");
    check(Clock::parseUtc("2000-02-29T00:00:00", utc) && utc == 951782400, "leap century");
    check(Clock::parseUtc("2024-02-29T23:59:59.500Z", utc) && utc == 1709251199, "milliseconds");
    check(!Clock::parseUtc("2023-02-29T00:00:00Z", utc), "non-leap February");
    check(!Clock::parseUtc("2027-01-01T24:00:00", utc), "invalid hour");
    check(!Clock::parseUtc("2025-11-31T12:32:45", utc), "invalid day");
    check(!Clock::parseUtc("2025-10-01T22:42:11junk", utc), "invalid suffix");
    check(!Clock::parseUtc("2025-10-01T22:42", utc), "incomplete timestamp");
    check(Clock::parseZone("+05:45", offset) && offset == 345, "quarter-hour offset");
    check(Clock::parseZone("-00:30", offset) && offset == -30, "negative sub-hour offset");
    check(Clock::parseZone("3", offset) && offset == 180, "unsigned hours");
    check(Clock::parseZone("-12", offset) && offset == -720, "west limit");
    check(Clock::parseZone("+14:00", offset) && offset == 840, "east limit");
    check(!Clock::parseZone("-12:15", offset), "west of limit");
    check(!Clock::parseZone("+14:30", offset), "east of limit");
    check(!Clock::parseZone("+01:60", offset), "bad minutes");
    check(!Clock::parseZone("+-1", offset), "bad sign");
    check(!Clock::parseZone("3:02x", offset), "trailing characters");
    return failed == 0 ? 0 : 1;
}
