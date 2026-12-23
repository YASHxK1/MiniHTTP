#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

#include "http.hpp"
#include "thread_pool.hpp"

namespace http {

/// TCP server: owns the listening socket, accepts connections on the main
/// thread, and dispatches each connection to a fixed thread pool. One pool
/// task serves one connection for its entire lifetime (including keep-alive
/// requests), so request handling is single-threaded per connection.
///
/// Routes must be registered before run(); the accept loop then only reads
/// them, so no synchronization is required for lookups. Handlers must be
/// thread-safe because they run concurrently on different connections.
class Server {
public:
    using Handler = std::function<Response(const Request&)>;

    struct Config {
        std::uint16_t port = 8080;              // 0 selects an ephemeral port
        std::size_t workers = 0;                // 0 -> hardware concurrency
        std::size_t max_body_size = 1u << 20;   // 1 MiB
        std::size_t max_header_size = 32u * 1024;
        int keep_alive_timeout_sec = 5;         // idle time before closing
        int accept_backlog = 128;
    };

    explicit Server(Config config);
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /// Registers a handler for an exact method + path pair.
    /// Must be called before run().
    void route(std::string method, std::string path, Handler handler);

    /// Binds, listens, and runs the accept loop until shutdown() is called.
    /// @throws std::runtime_error if socket setup fails.
    void run();

    /// Requests a graceful stop: the accept loop exits and in-flight
    /// connections finish their current request. Async-signal-safe.
    void shutdown();

    /// Actual bound port (useful when configured with port 0). Valid once
    /// run() has called listen(); until then it returns 0.
    std::uint16_t port() const { return bound_port_.load(std::memory_order_acquire); }

    std::size_t worker_count() const { return pool_.worker_count(); }
    std::uint64_t active_connections() const {
        return active_connections_.load(std::memory_order_relaxed);
    }
    std::uint64_t uptime_seconds() const;

private:
    void handle_connection(int client_fd);
    Response dispatch(const Request& request);
    bool send_all(int fd, std::string_view data);

    Config config_;
    int listen_fd_ = -1;
    int shutdown_pipe_[2] = {-1, -1};
    ThreadPool pool_;
    std::map<std::pair<std::string, std::string>, Handler> routes_;
    std::chrono::steady_clock::time_point started_at_ = std::chrono::steady_clock::now();
    std::atomic<std::uint16_t> bound_port_{0};
    std::atomic<bool> stopping_{false};
    std::atomic<std::uint64_t> active_connections_{0};
};

}  // namespace http
