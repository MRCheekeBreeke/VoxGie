#pragma once
#include <algorithm>
#include <chrono>

namespace voxgie {
// Single-threaded monotonic token bucket. Call ready() before take(); timestamps
// can be injected in tests. Capacity and refill rate are fixed at construction.
class RateBucket {
public:
    using Clock=std::chrono::steady_clock;
    RateBucket(double capacity,double per_second):capacity_(capacity),per_second_(per_second),tokens_(capacity) {}
    bool ready(Clock::time_point now,double cost=1.0) {
        if(!initialized_) {last_=now;initialized_=true;}
        else if(now>last_) {
            tokens_=std::min(capacity_,tokens_+std::chrono::duration<double>(now-last_).count()*per_second_);
            last_=now;
        }
        return tokens_>=cost;
    }
    void take(double cost=1.0) {tokens_-=cost;}
private:
    double capacity_,per_second_,tokens_;
    Clock::time_point last_{};
    bool initialized_=false;
};
}
