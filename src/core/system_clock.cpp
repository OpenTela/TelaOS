#include "core/system_clock.h"
#include "core/yaml_config.h"
#include "utils/timezone.h"
#include <Arduino.h>
#include <esp_system.h>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <sys/time.h>

namespace {

bool validOffset(int minutes) {
    return minutes >= -12 * 60 && minutes <= 14 * 60;
}

bool leapYear(int year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

// Interpreting an incoming UTC timestamp must not change the process timezone.
int64_t civilSeconds(const std::tm& date) {
    const int year = date.tm_year + 1900;
    int days = date.tm_mday - 1;
    for (int y = 1970; y < year; ++y)
        days += leapYear(y) ? 366 : 365;
    for (int m = 1; m <= date.tm_mon; ++m)
        days += SystemClock::monthLength(year, m);
    return ((int64_t(days) * 24 + date.tm_hour) * 60 + date.tm_min) * 60 + date.tm_sec;
}

bool digits(std::string_view text, int& number) {
    if (text.empty())
        return false;
    number = 0;
    for (char c : text) {
        if (c < '0' || c > '9')
            return false;
        number = number * 10 + c - '0';
    }
    return true;
}

bool sameMinute(const std::tm& a, const std::tm& b) {
    return a.tm_year == b.tm_year && a.tm_mon == b.tm_mon && a.tm_mday == b.tm_mday
        && a.tm_hour == b.tm_hour && a.tm_min == b.tm_min;
}

} // namespace

SystemClock& SystemClock::instance() {
    static SystemClock clock;
    return clock;
}

int SystemClock::monthLength(int year, int month) {
    static constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12)
        return 0;
    if (month == 2 && leapYear(year))
        return 29;
    return lengths[month - 1];
}

bool SystemClock::parseZone(std::string_view text, int& minutes) {
    if (text.empty())
        return false;
    const bool west = text.front() == '-';
    if (west || text.front() == '+')
        text.remove_prefix(1);
    const auto separator = text.find(':');
    const auto hours = text.substr(0, separator);
    int h, m = 0;
    if (hours.size() > 2 || !digits(hours, h))
        return false;
    if (separator != std::string_view::npos) {
        const auto part = text.substr(separator + 1);
        if (part.size() != 2 || !digits(part, m) || m > 59)
            return false;
    }
    const int value = (h * 60 + m) * (west ? -1 : 1);
    if (!validOffset(value))
        return false;
    minutes = value;
    return true;
}

bool SystemClock::parseUtc(std::string_view text, time_t& utc) {
    if (!text.empty() && text.back() == 'Z')
        text.remove_suffix(1);
    if (text.size() < 19)
        return false;
    const bool separators = text[4] == '-' && text[7] == '-' && text[10] == 'T'
                         && text[13] == ':' && text[16] == ':';
    if (!separators)
        return false;
    if (text.size() > 19) {
        if (text[19] != '.' || text.size() == 20)
            return false;
        for (char c : text.substr(20)) {
            if (c < '0' || c > '9')
                return false;
        }
    }
    std::tm date{};
    int year, month;
    const bool parsed = digits(text.substr(0, 4), year) && digits(text.substr(5, 2), month)
        && digits(text.substr(8, 2), date.tm_mday) && digits(text.substr(11, 2), date.tm_hour)
        && digits(text.substr(14, 2), date.tm_min) && digits(text.substr(17, 2), date.tm_sec);
    if (!parsed || year < 1970 || year > 2099)
        return false;
    const bool badDay = date.tm_mday < 1 || date.tm_mday > monthLength(year, month);
    const bool badTime = date.tm_hour > 23 || date.tm_min > 59 || date.tm_sec > 59;
    if (badDay || badTime)
        return false;
    date.tm_year = year - 1900;
    date.tm_mon = month - 1;
    const auto value = civilSeconds(date);
    if (value > std::numeric_limits<time_t>::max())
        return false;
    utc = static_cast<time_t>(value);
    return true;
}

void SystemClock::defineSettings(YamlConfig& config) {
    config.define("clock.auto_time", VarType::Bool, true);
    config.define("clock.hour12", VarType::Bool, false);
    config.define("clock.zone_minutes", VarType::Int, automaticZone);
    config.define("clock.synced_minutes", VarType::Int, automaticZone);
#ifdef TELAOS_SIM
    config.define("clock.shift_seconds", VarType::String, P::String("0"));
#endif
}

void SystemClock::load(YamlConfig& config) {
    settings = &config;
    autoTime = config.getBool("clock.auto_time");
    useAmPm = config.getBool("clock.hour12");
    zone = config.getInt("clock.zone_minutes");
    syncedZone = config.getInt("clock.synced_minutes");
    if (!validOffset(zone))
        zone = automaticZone;
    if (!validOffset(syncedZone))
        syncedZone = automaticZone;
    applyZone();
#ifdef TELAOS_SIM
    const auto saved = config.getString("clock.shift_seconds");
    const auto shift = std::strtoll(saved.c_str(), nullptr, 10);
    const bool usable = shift >= -4102444800LL && shift <= 4102444800LL;
    SimTela::setClockShift(!autoTime && usable ? shift : 0);
#endif
}

void SystemClock::applyZone() {
    const int minutes = zoneAutomatic() ? syncedZone : zone;
    if (minutes == automaticZone) {
#ifdef TELAOS_SIM
        SimTela::restoreLocalZone();
#else
        setLocalTimezone("UTC0");
#endif
        return;
    }
    // POSIX TZ signs are reversed. Keep the sign even for offsets under an hour.
    char spec[20];
    const int absolute = std::abs(minutes);
    snprintf(spec, sizeof(spec), "UTC%c%d:%02d", minutes < 0 ? '+' : '-', absolute / 60, absolute % 60);
    setLocalTimezone(spec);
}

void SystemClock::setZone(int minutes) {
    const bool allowed = minutes == automaticZone || validOffset(minutes);
    if (!allowed || zone == minutes)
        return;
    zone = minutes;
    applyZone();
    if (settings)
        settings->set("clock.zone_minutes", zone);
}

void SystemClock::setTwelveHour(bool enabled) {
    useAmPm = enabled;
    if (settings)
        settings->set("clock.hour12", enabled);
}

bool SystemClock::valid() const {
    return ::time(nullptr) >= 946684800; // 2000-01-01 UTC
}

std::tm SystemClock::local() const {
    const time_t stamp = ::time(nullptr);
    if (const auto* value = std::localtime(&stamp))
        return *value;
    return {};
}

int SystemClock::offset() const {
    if (!zoneAutomatic())
        return zone;
    if (syncedZone != automaticZone)
        return syncedZone;
    const auto now = ::time(nullptr);
    const auto* localDate = std::localtime(&now);
    if (!localDate || localDate->tm_year < 70)
        return 0;
    return static_cast<int>((civilSeconds(*localDate) - now) / 60);
}

void SystemClock::format(char (&buffer)[16]) const {
    const auto date = local();
    const int h = date.tm_hour;
    if (useAmPm) {
        const int displayHour = h % 12 == 0 ? 12 : h % 12;
        snprintf(buffer, sizeof(buffer), "%d:%02d %s", displayHour, date.tm_min, h < 12 ? "AM" : "PM");
    } else {
        snprintf(buffer, sizeof(buffer), "%02d:%02d", h, date.tm_min);
    }
}

bool SystemClock::setUtc(time_t utc) {
#ifdef TELAOS_SIM
    SimTela::setClockShift(utc - SimTela::clockSource());
    return true;
#else
    timeval tv{};
    tv.tv_sec = utc;
    return settimeofday(&tv, nullptr) == 0;
#endif
}

bool SystemClock::setLocal(std::tm value) {
    const auto requested = value;
    value.tm_isdst = -1;
    const auto stamp = std::mktime(&value);
    // Reject invalid dates and times inside a spring daylight-saving gap.
    if (stamp == -1 || !sameMinute(requested, value))
        return false;
    if (!setUtc(stamp))
        return false;
    autoTime = false;
    if (settings) {
#ifdef TELAOS_SIM
        char shift[24];
        snprintf(shift, sizeof(shift), "%lld", static_cast<long long>(SimTela::savedClockShift()));
        settings->setMany({{"clock.auto_time", false}, {"clock.shift_seconds", P::String(shift)}});
#else
        settings->set("clock.auto_time", false);
#endif
    }
    return true;
}

void SystemClock::useAutomaticTime() {
    autoTime = true;
#ifdef TELAOS_SIM
    SimTela::setClockShift(0);
#endif
    if (settings)
        settings->set("clock.auto_time", true);
}

bool SystemClock::sync(std::string_view timestamp, std::string_view zoneText) {
    time_t utc = 0;
    int minutes = 0;
    if (!timestamp.empty() && !parseUtc(timestamp, utc))
        return false;
    if (!zoneText.empty() && !parseZone(zoneText, minutes))
        return false;
    if (autoTime && !timestamp.empty() && !setUtc(utc))
        return false;
    if (!zoneText.empty() && syncedZone != minutes) {
        syncedZone = minutes;
        if (zoneAutomatic())
            applyZone();
        if (settings)
            settings->set("clock.synced_minutes", minutes);
    }
    return true;
}
