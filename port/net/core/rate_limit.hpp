// port/net core: what a server allows a source in a while, by the wall clock (ms of a steady clock), as plain numbers
#pragma once
#include <algorithm>
#include <stdint.h>
#include <unordered_map>

namespace net
{
// Wrong passwords by IP: kTries within a minute of the first and that IP waits for the minute's end. When the table is
// full the oldest entry makes room, so strangers can't lock others out by filling it
class PasswordTries
{
  public:
    static const int kTries = 5;
    static const size_t kMaxIPs = 1024;
    static const long long kMinuteMs = 60 * 1000;

    bool Locked(uint32_t ip, long long nowMs)
    {
        const auto it = mByIP.find(ip);
        if (it != mByIP.end() && nowMs - it->second.sinceMs >= kMinuteMs)
        {
            mByIP.erase(it);
            return false;
        }
        return it != mByIP.end() && it->second.count >= kTries;
    }

    void Wrong(uint32_t ip, long long nowMs)
    {
        if (!mByIP.count(ip) && mByIP.size() >= kMaxIPs)
        {
            mByIP.erase(std::min_element(mByIP.begin(), mByIP.end(),
                                         [](const std::pair<const uint32_t, Entry>& a, const std::pair<const uint32_t, Entry>& b) {
                                             return a.second.sinceMs < b.second.sinceMs;
                                         }));
        }
        Entry& e = mByIP[ip];
        e.sinceMs = e.count++ ? e.sinceMs : nowMs;
    }

  private:
    struct Entry
    {
        int count = 0;
        long long sinceMs = 0;
    };
    std::unordered_map<uint32_t, Entry> mByIP;
};
} // namespace net
