#include "server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <stdexcept>
#include <system_error>

namespace http {
namespace {

/// RAII file descriptor wrapper: closes on scope exit unless released.
class FdGuard {
public:
    explicit FdGuard(int fd) : fd_(fd) {}
    ~FdGuard() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;

    int get() const { return fd_; }

private:
    int fd_;
};

}  // namespace

namespace {

/// Resolves the configured worker count before the thread pool is
/// constructed (0 means "one worker per hardware thread").
std::size_t resolve_worker_count(std::size_t configured) {
    if (configured != 0) {
        return configured;
    }
    const unsigned hardware = std::thread::hardware_concurrency();
    return hardware == 0 ? 4 : static_cast<std::size_t>(hardware);
}

}  // namespace

Server::Server(Config config)
    : config_(config),
      pool_(resolve_worker_count(config_.workers)) {
    if (config_.keep_alive_timeout_sec <= 0) {
        config_.keep_alive_timeout_sec = 5;
    }
    if (::pipe(shutdown_pipe_) != 0) {
        throw std::runtime_error(
            std::string("failed to create shutdown pipe: ") + std::strerror(errno));
    }
}

Server::~Server() {
    shutdown();
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
    }
    ::close(shutdown_pipe_[0]);
    ::close(shutdown_pipe_[1]);
}

void Server::route(std::string method, std::string path, Handler handler) {
    routes_[{std::move(method), std::move(path)}] = std::move(handler);
}

std::uint64_t Server::uptime_seconds() const {
    const auto elapsed = std::chrono::steady_clock::now() - started_at_;
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(elapsed).count());
}

void Server::run() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        throw std::runtime_error(
            std::string("socket() failed: ") + std::strerror(errno));
    }

    int reuse = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(config_.port);
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        throw std::runtime_error("failed to bind port " +
                                 std::to_string(config_.port) + ": " +
                                 std::strerror(errno));
    }
    if (::listen(listen_fd_, config_.accept_backlog) != 0) {
        throw std::runtime_error(
            std::string("listen() failed: ") + std::strerror(errno));
    }

    // Resolve the actual port (supports the ephemeral port 0 case).
    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
        bound_port_.store(ntohs(bound.sin_port), std::memory_order_release);
    }

    // Writes to a closed socket must not kill the process.
    ::signal(SIGPIPE, SIG_IGN);

    while (!stopping_.load(std::memory_order_acquire)) {
        pollfd fds[2] = {
            {listen_fd_, POLLIN, 0},
            {shutdown_pipe_[0], POLLIN, 0},
        };
        const int ready = ::poll(fds, 2, -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error(
                std::string("poll() failed: ") + std::strerror(errno));
        }
        if (fds[1].revents & POLLIN) {
            break;  // shutdown requested
        }
        if ((fds[0].revents & POLLIN) == 0) {
            continue;
        }

        const int client_fd = ::accept(listen_fd_, nullptr, nullptr);
        if (client_fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            break;
        }

        int nodelay = 1;
        ::setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

        // Each connection is one pool task for its whole lifetime.
        pool_.submit([this, client_fd] { handle_connection(client_fd); });
    }
}

void Server::shutdown() {
    bool expected = false;
    if (stopping_.compare_exchange_strong(expected, true)) {
        const char wake = 1;
        ssize_t ignored = ::write(shutdown_pipe_[1], &wake, 1);
        (void)ignored;  // the pipe is only ever read once; failure is harmless
    }
}

bool Server::send_all(int fd, std::string_view data) {
    while (!data.empty()) {
        const ssize_t sent =
            ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;  // client went away or socket error
        }
        data.remove_prefix(static_cast<std::size_t>(sent));
    }
    return true;
}

void Server::handle_connection(int client_fd) {
    FdGuard guard(client_fd);
    active_connections_.fetch_add(1, std::memory_order_relaxed);
    struct ConnectionCounter {
        std::atomic<std::uint64_t>& counter;
        ~ConnectionCounter() { counter.fetch_sub(1, std::memory_order_relaxed); }
    } counter{active_connections_};

    std::string buffer;
    for (;;) {
        ParseResult parsed =
            parse_request(buffer, config_.max_body_size, config_.max_header_size);

        if (parsed.needs_more_data) {
            pollfd fds[2] = {
                {client_fd, POLLIN, 0},
                {shutdown_pipe_[0], POLLIN, 0},
            };
            // Fully idle connections get the keep-alive timeout; partial
            // requests get a longer window to finish arriving.
            const int timeout_ms =
                buffer.empty() ? config_.keep_alive_timeout_sec * 1000 : 30'000;
            const int ready = ::poll(fds, 2, timeout_ms);
            if (ready < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return;
            }
            if (ready == 0) {
                if (!buffer.empty()) {
                    (void)send_all(client_fd, serialize_response(
                        Response::error(408, "timed out reading request"), false));
                }
                return;  // idle keep-alive connection: close silently
            }
            if (fds[1].revents & POLLIN) {
                return;  // server shutting down
            }
            if ((fds[0].revents & (POLLIN | POLLHUP)) == 0) {
                return;
            }

            char chunk[16 * 1024];
            const ssize_t received = ::recv(client_fd, chunk, sizeof(chunk), 0);
            if (received < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return;
            }
            if (received == 0) {
                return;  // client closed the connection
            }
            buffer.append(chunk, static_cast<std::size_t>(received));
            continue;
        }

        if (!parsed.ok) {
            (void)send_all(client_fd,
                           serialize_response(Response::error(parsed.error_status,
                                                              parsed.error_message),
                                              false));
            return;
        }

        buffer.erase(0, parsed.consumed);
        const Response response = dispatch(parsed.request);
        const bool head_request = parsed.request.method == "HEAD";
        const bool keep_alive =
            wants_keep_alive(parsed.request) && !stopping_.load(std::memory_order_acquire);
        (void)send_all(client_fd, serialize_response(response, keep_alive, head_request));
        if (!keep_alive) {
            return;
        }
    }
}

Response Server::dispatch(const Request& request) {
    try {
        // HEAD is served by the GET handler with the body stripped.
        const std::string& method = request.method == "HEAD" ? std::string("GET")
                                                             : request.method;
        if (auto it = routes_.find({method, request.path}); it != routes_.end()) {
            return it->second(request);
        }
    } catch (const HttpError& e) {
        return Response::error(e.status(), e.what());
    } catch (const std::invalid_argument& e) {
        return Response::error(400, e.what());
    } catch (const std::overflow_error& e) {
        return Response::error(422, e.what());
    } catch (const std::exception&) {
        return Response::error(500, "internal server error");
    }

    // Distinguish 405 from 404: does any route use this path?
    for (const auto& [key, handler] : routes_) {
        if (key.second == request.path) {
            return Response::error(405, "method not allowed for this path");
        }
    }
    return Response::error(404, "no such route");
}

}  // namespace http
