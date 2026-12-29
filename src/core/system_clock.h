#pragma once

#include <cstdint>
#include <ctime>
#include <string_view>

class YamlConfig;

// One wall clock for the launcher, console, BLE sync and applications.
// Uptime, wake deadlines and script timers remain monotonic.
class SystemClock {
public:
    static SystemClock& instance();
    static void defineSettings(YamlConfig& config);
    void load(YamlConfig& config);

    static constexpr int automaticZone = 1440;
    static constexpr int firstYear = 2000;
    static constexpr int lastYear = sizeof(time_t) == 4 ? 2037 : 2099;
    static int monthLength(int year, int month);
    static bool parseZone(std::string_view text, int& minutes);
    static bool parseUtc(std::string_view text, time_t& utc);

    std::tm local() const;
    bool valid() const;
    void format(char (&buffer)[16]) const;
    int offset() const;
    bool zoneAutomatic() const { return zone == automaticZone; }
    bool automatic() const { return autoTime; }
    bool twelveHour() const { return useAmPm; }

    void setZone(int minutes);
    void setTwelveHour(bool enabled);
    void useAutomaticTime();
    bool setLocal(std::tm value);
    bool setUtc(time_t utc);
    bool sync(std::string_view timestamp, std::string_view zoneText);

private:
    void applyZone();
    int zone = automaticZone;
    int syncedZone = automaticZone;
    bool autoTime = true;
    bool useAmPm = false;
    YamlConfig* settings = nullptr;
};
