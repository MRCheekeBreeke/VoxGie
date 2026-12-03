#include "voxgie/rate_limit.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if(!(x)){std::cerr<<"FAIL "<<__LINE__<<'\n';return 1;} } while(0)
int main() {
    using namespace std::chrono_literals;
    using voxgie::RateBucket;
    RateBucket bucket(3,2);auto t=RateBucket::Clock::time_point{}+1s;
    for(int i=0;i<3;++i){CHECK(bucket.ready(t));bucket.take();}
    CHECK(!bucket.ready(t));CHECK(!bucket.ready(t+499ms));CHECK(bucket.ready(t+500ms));bucket.take();
    CHECK(!bucket.ready(t+500ms));CHECK(!bucket.ready(t-100s));
    CHECK(bucket.ready(t+100s));for(int i=0;i<3;++i){CHECK(bucket.ready(t+100s));bucket.take();}CHECK(!bucket.ready(t+100s));
    // Epoch zero is a valid injected timestamp, not an initialization sentinel.
    RateBucket at_epoch(1,2);auto zero=RateBucket::Clock::time_point{};
    CHECK(at_epoch.ready(zero));at_epoch.take();CHECK(!at_epoch.ready(zero+499ms));CHECK(at_epoch.ready(zero+500ms));at_epoch.take();
    CHECK(!at_epoch.ready(zero+500ms));CHECK(!at_epoch.ready(zero-1s));CHECK(at_epoch.ready(zero+1s));
    RateBucket weighted(8,4);CHECK(weighted.ready(t,8));weighted.take(8);CHECK(!weighted.ready(t+1s,8));CHECK(weighted.ready(t+1s,4));weighted.take(4);CHECK(!weighted.ready(t+1s,1));CHECK(weighted.ready(t+3s,8));
    std::cout<<"Token bucket capacity, refill and monotonic time passed\n";
}
