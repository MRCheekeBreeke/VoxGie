#pragma once
#include <cstddef>
namespace voxgie {
// Amortize steady-clock reads across fast O(1) scan skips while rechecking
// before the first step and immediately after any non-trivial operation.
class ScanClockBudget {
    std::size_t stride_;
    std::size_t fast_steps_=0;
    bool force_check_=true;
    bool expired_=false;
public:
    explicit constexpr ScanClockBudget(std::size_t stride=64) noexcept : stride_(stride?stride:1) {}
    constexpr void note_heavy_step() noexcept {force_check_=true;}
    template<class ClockExpired>
    bool allow_step(ClockExpired&& clock_expired) {
        if(expired_)return false;
        if(force_check_ || fast_steps_>=stride_) {
            force_check_=false;fast_steps_=0;
            if(clock_expired()) {expired_=true;return false;}
        }
        ++fast_steps_;
        return true;
    }
};
}
