#pragma once
#include "voxgie/net.hpp"
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace voxgie {
// TLS 1.2 with either ECDHE-PSK or pinned mutual ECDHE-ECDSA certificates,
// both using ChaCha20-Poly1305. Trust material is provisioned out of band;
// no plaintext or cross-mode fallback occurs.
inline constexpr int secure_error=-1, secure_want_read=-2, secure_want_write=-3;
bool generate_secure_key(const std::filesystem::path& path, std::string& error);
bool valid_secure_identity(std::string_view identity);
bool generate_certificate_pair(const std::filesystem::path& cert,const std::filesystem::path& key,std::string& error);
class SecureConfig {
    struct Impl;std::unique_ptr<Impl> impl_;
    explicit SecureConfig(std::unique_ptr<Impl> impl);
    friend class SecureStream;
public:
    ~SecureConfig();
    SecureConfig(const SecureConfig&)=delete;SecureConfig& operator=(const SecureConfig&)=delete;
    static std::shared_ptr<SecureConfig> load(const std::filesystem::path& path,bool server,std::string& error,std::string_view identity={});
    static std::shared_ptr<SecureConfig> load_users(const std::filesystem::path& path,std::string& error);
    static std::shared_ptr<SecureConfig> load_certificates(const std::filesystem::path& cert,const std::filesystem::path& key,const std::filesystem::path& trust,bool server,std::string& error);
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
    const char* protocol() const;
};
// Wait for a nonblocking TLS operation; never waits past the given timeout.
bool secure_wait(Socket fd,int status,int timeout_ms);
}
