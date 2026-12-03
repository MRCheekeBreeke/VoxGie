#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <utility>

namespace voxgie {
// One synchronous in-process client. Only the server thread accesses World;
// requests and immutable replies cross this bounded mailbox, never a socket.
class LocalTransport {
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string request_, response_;
    bool pending_=false, answered_=false, in_flight_=false, closed_=false;
public:
    bool request(std::string command, std::string& response) {
        std::unique_lock lock(mutex_);
        if(closed_ || in_flight_) return false;
        in_flight_=true; request_=std::move(command); pending_=true; changed_.notify_all();
        changed_.wait(lock,[&]{return answered_ || closed_;});
        if(!answered_) {in_flight_=false; return false;}
        response=std::move(response_); answered_=false; in_flight_=false;
        return true;
    }
    bool take(std::string& command) {
        std::lock_guard lock(mutex_);
        if(closed_ || !pending_) return false;
        command=std::move(request_); pending_=false; return true;
    }
    void respond(std::string response) {
        std::lock_guard lock(mutex_);
        if(!closed_) {response_=std::move(response); answered_=true; changed_.notify_all();}
    }
    void wait_for_request(std::chrono::milliseconds duration) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock,duration,[&]{return pending_ || closed_;});
    }
    void close() {
        std::lock_guard lock(mutex_); closed_=true; changed_.notify_all();
    }
    bool closed() {std::lock_guard lock(mutex_); return closed_;}
};
}
