#pragma once
#include "voxgie/cached_chunk.hpp"
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <variant>

namespace voxgie {
struct LocalChunkRequest {
    Vec3 coord;
    std::int64_t known=-1;
    bool sky=false;
};
struct LocalChunkReply {
    std::string error;
    bool same=false;
    std::int64_t revision=-1;
    int uniform=-1;
    std::shared_ptr<const CachedChunk> chunk;
    std::shared_ptr<const SkyOccluders> sky;
    std::string entities;
};
using LocalRequest=std::variant<std::string,LocalChunkRequest>;
using LocalResponse=std::variant<std::string,LocalChunkReply>;
// One synchronous in-process client. Only the server thread accesses World;
// requests and immutable replies cross this bounded mailbox, never a socket.
class LocalTransport {
    std::mutex mutex_;
    std::condition_variable changed_;
    LocalRequest request_;
    LocalResponse response_;
    bool pending_=false, answered_=false, in_flight_=false, closed_=false;
    template<class Request,class Response>
    bool exchange(Request command, Response& response) {
        std::unique_lock lock(mutex_);
        if(closed_ || in_flight_) return false;
        in_flight_=true; request_=std::move(command); pending_=true; changed_.notify_all();
        changed_.wait(lock,[&]{return answered_ || closed_;});
        if(!answered_) {in_flight_=false;return false;}
        auto value=std::get_if<Response>(&response_);
        if(!value) {answered_=false;in_flight_=false;return false;}
        response=std::move(*value);answered_=false;in_flight_=false;
        return true;
    }
public:
    bool request(std::string command, std::string& response) {return exchange(std::move(command),response);}
    bool request_chunk(LocalChunkRequest command, LocalChunkReply& response) {return exchange(command,response);}
    bool take(LocalRequest& command) {
        std::lock_guard lock(mutex_);
        if(closed_ || !pending_) return false;
        command=std::move(request_);pending_=false;return true;
    }
    void respond(LocalResponse response) {
        std::lock_guard lock(mutex_);
        if(!closed_) {response_=std::move(response);answered_=true;changed_.notify_all();}
    }
    void wait_for_request(std::chrono::milliseconds duration) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock,duration,[&]{return pending_ || closed_;});
    }
    void close() {
        std::lock_guard lock(mutex_);closed_=true;changed_.notify_all();
    }
    bool closed() {std::lock_guard lock(mutex_);return closed_;}
};
}
