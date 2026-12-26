#pragma once
#include <cstdint>
#include <string_view>

namespace dementre {
// SDL ticks wrap every ~49 days. Use elapsed differences for these short
// intervals. User activity and a worker finishing both restart the idle clock.
class IdleClock {
    uint32_t last,beat;
public:
    explicit IdleClock(uint32_t now):last(now),beat(now){}
    void active(uint32_t now){last=beat=now;}
    uint32_t seconds(uint32_t now)const{return (now-last)/1000;}
    bool quiet(uint32_t now)const{return seconds(now)>=10;}
    bool checkpoint(uint32_t now){
        if(now-beat<60000u)return false;
        beat=now;
        return true;
    }
};

// The last operation may have died before it was able to report an error.
// This is a one-launch precaution, not an assertion about the cause of a crash.
inline bool interruptedSchedule(std::string_view previous){
    const auto start=previous.rfind(" auto 0\n");
    if(start==previous.npos)return false;
    const auto tail=previous.substr(start);
    return tail.find(" finish ")==tail.npos&&tail.find(" shutdown ")==tail.npos&&
           (tail.find(" catalog-sync 0\n")!=tail.npos||tail.find(" catalog-auto 0\n")!=tail.npos||
            tail.find(" source-sync 0\n")!=tail.npos);
}
}
