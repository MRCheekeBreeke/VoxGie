#pragma once
#include "voxgie/net.hpp"
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace voxgie {
// TLS 1.2 ECDHE-PSK with ChaCha20-Poly1305. The 32-byte random key is a
// shared bearer credential; provisioning it out of band is mandatory.
// No plaintext fallback occurs when this transport is requested.
inline constexpr int secure_error=-1, secure_want_read=-2, secure_want_write=-3;
bool generate_secure_key(const std::filesystem::path& path, std::string& error);
bool valid_secure_identity(std::string_view identity);
class SecureConfig {
    struct Impl;std::unique_ptr<Impl> impl_;
    explicit SecureConfig(std::unique_ptr<Impl> impl);
    friend class SecureStream;
public:
    ~SecureConfig();
    SecureConfig(const SecureConfig&)=delete;SecureConfig& operator=(const SecureConfig&)=delete;
    static std::shared_ptr<SecureConfig> load(const std::filesystem::path& path,bool server,std::string& error,std::string_view identity={});
    static std::shared_ptr<SecureConfig> load_users(const std::filesystem::path& path,std::string& error);
};
class SecureStream {
    struct Impl;std::unique_ptr<Impl> impl_;
public:
    SecureStream(std::shared_ptr<SecureConfig> config,Socket socket);
    ~SecureStream();
    SecureStream(const SecureStream&)=delete;SecureStream& operator=(const SecureStream&)=delete;
    bool valid() const;
    int handshake(); // 1 complete, secure_want_read/write, or secure_error
    int read(char* data,std::size_t size); // positive bytes, 0 orderly close, or negative status
    int write(const char* data,std::size_t size); // positive bytes or negative status
    bool pending() const;
    // Only meaningful after a successful handshake; empty name means group PSK.
    std::string identity() const;
    bool can_edit() const;
};
// Wait for a nonblocking TLS operation; never waits past the given timeout.
bool secure_wait(Socket fd,int status,int timeout_ms);
}
