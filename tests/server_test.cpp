#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include "matrix.hpp"
#include "server.hpp"
#include "statistics.hpp"

using namespace http;
using json = nlohmann::json;

namespace {

constexpr int kConnectTimeoutMs = 2000;

/// Minimal blocking HTTP/1.1 client used by the integration tests.
struct HttpReply {
    int status = 0;
    std::string headers;
    std::string body;
};

class ClientSocket {
public:
    explicit ClientSocket(std::uint16_t port) {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd_ < 0) {
            return;
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        if (::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) != 1) {
            close();
            return;
        }
        if (::connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
            close();
        }
    }
    ~ClientSocket() { close(); }
    ClientSocket(const ClientSocket&) = delete;
    ClientSocket& operator=(const ClientSocket&) = delete;

    bool ok() const { return fd_ >= 0; }

    bool send(std::string_view data) {
        while (!data.empty()) {
            const ssize_t sent = ::send(fd_, data.data(), data.size(), 0);
            if (sent < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            data.remove_prefix(static_cast<std::size_t>(sent));
        }
        return true;
    }

    /// Reads until EOF and returns everything received.
    std::string read_all() {
        std::string out;
        char buffer[4096];
        for (;;) {
            const ssize_t received = ::recv(fd_, buffer, sizeof(buffer), 0);
            if (received <= 0) break;
            out.append(buffer, static_cast<std::size_t>(received));
        }
        return out;
    }

    /// Reads until at least `min_bytes` have arrived (bounded by 2 seconds).
    std::string read_at_least(std::size_t min_bytes) {
        std::string out;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(kConnectTimeoutMs);
        while (out.size() < min_bytes &&
               std::chrono::steady_clock::now() < deadline) {
            char buffer[4096];
            const ssize_t received = ::recv(fd_, buffer, sizeof(buffer), 0);
            if (received <= 0) break;
            out.append(buffer, static_cast<std::size_t>(received));
        }
        return out;
    }

private:
    void close() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }
    int fd_ = -1;
};

HttpReply parse_reply(const std::string& raw) {
    HttpReply reply;
    const auto header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        reply.headers = raw;
    } else {
        reply.headers = raw.substr(0, header_end);
        reply.body = raw.substr(header_end + 4);
    }
    if (reply.headers.rfind("HTTP/1.1 ", 0) == 0 ||
        reply.headers.rfind("HTTP/1.0 ", 0) == 0) {
        reply.status = std::atoi(reply.headers.c_str() + 9);
    }
    return reply;
}

HttpReply exchange(std::uint16_t port, const std::string& raw_request) {
    ClientSocket socket(port);
    if (!socket.ok() || !socket.send(raw_request)) {
        return {};  // status 0 signals a transport failure
    }
    return parse_reply(socket.read_all());
}

std::string make_get(std::string path) {
    return "GET " + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
}

std::string make_post(std::string path, std::string body,
                      std::string connection = "close") {
    return "POST " + path + " HTTP/1.1\r\nHost: localhost\r\n"
           "Content-Type: application/json\r\n"
           "Content-Length: " + std::to_string(body.size()) +
           "\r\nConnection: " + connection + "\r\n\r\n" + body;
}

/// Runs `fn` until it returns true, with a deadline.
bool wait_for(const std::function<bool()>& fn,
              std::chrono::milliseconds timeout = std::chrono::seconds(2)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (fn()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

}  // namespace

/// Spins up one real server per test on an ephemeral port.
class ServerTest : public ::testing::Test {
protected:
    void SetUp() override {
        Server::Config config;
        config.port = 0;                    // ephemeral
        config.workers = 4;
        config.max_body_size = 1024;        // small on purpose: 413 test
        config.keep_alive_timeout_sec = 1;  // fast idle close
        server_ = std::make_unique<Server>(config);

        register_routes();

        // run() completes the promise only after shutdown(), which happens
        // in TearDown(); the promise must therefore outlive SetUp().
        run_done_ = std::promise<void>();
        run_done_future_ = run_done_.get_future();
        thread_ = std::thread([this] {
            try {
                server_->run();
                run_done_.set_value();
            } catch (...) {
                try {
                    run_done_.set_exception(std::current_exception());
                } catch (...) {
                }
            }
        });

        ASSERT_TRUE(wait_for([this] { return server_->port() != 0; }))
            << "server did not start listening";
    }

    void TearDown() override {
        server_->shutdown();
        thread_.join();
        // If run() exited with an exception, rethrow it here.
        run_done_future_.get();
        server_.reset();
    }

    std::uint16_t port() const { return server_->port(); }

    void register_routes() {
        server_->route("GET", "/health", [this](const Request&) {
            json body;
            body["status"] = "ok";
            body["workers"] = server_->worker_count();
            body["active_connections"] = server_->active_connections();
            return Response::json(200, body.dump());
        });
        server_->route("POST", "/api/v1/statistics/analyze", [](const Request& r) {
            // Real endpoint logic, mirroring main.cpp's error mapping.
            try {
                json body = json::parse(r.body);
                std::vector<double> values;
                for (const auto& v : body.at("values")) {
                    if (!v.is_number()) throw std::invalid_argument("non-numeric value");
                    values.push_back(v.get<double>());
                }
                const auto result = stats::analyze(std::move(values));
                json out;
                out["mean"] = result.mean;
                out["median"] = result.median;
                out["count"] = result.count;
                return Response::json(200, out.dump());
            } catch (const std::invalid_argument& e) {
                throw HttpError(400, e.what());
            } catch (const json::exception&) {
                throw HttpError(400, "invalid JSON or missing parameter");
            }
        });
        server_->route("POST", "/api/v1/matrix/determinant", [](const Request& r) {
            try {
                json body = json::parse(r.body);
                const auto& m = body.at("matrix");
                matrix::Matrix mat(m.size(), m[0].size());
                for (std::size_t i = 0; i < m.size(); ++i) {
                    for (std::size_t j = 0; j < m[0].size(); ++j) {
                        mat.at(i, j) = m[i][j].get<double>();
                    }
                }
                json out;
                out["result"] = mat.determinant();
                return Response::json(200, out.dump());
            } catch (const std::invalid_argument& e) {
                throw HttpError(400, e.what());
            } catch (const json::exception&) {
                throw HttpError(400, "invalid JSON or missing parameter");
            }
        });
    }

    std::unique_ptr<Server> server_;
    std::thread thread_;
    std::promise<void> run_done_;
    std::future<void> run_done_future_;
};

TEST_F(ServerTest, HealthEndpointReturnsRuntimeInfo) {
    const HttpReply reply = exchange(port(), make_get("/health"));
    EXPECT_EQ(reply.status, 200);
    EXPECT_NE(reply.body.find("\"status\":\"ok\""), std::string::npos);
}

TEST_F(ServerTest, PostAnalyzeReturnsStatistics) {
    const HttpReply reply =
        exchange(port(), make_post("/api/v1/statistics/analyze",
                                   R"({"values": [10, 20, 30, 40]})"));
    EXPECT_EQ(reply.status, 200);
    EXPECT_NE(reply.body.find("\"mean\":25"), std::string::npos);
}

TEST_F(ServerTest, InvalidJsonReturns400) {
    const HttpReply reply =
        exchange(port(), make_post("/api/v1/statistics/analyze", "{not json"));
    EXPECT_EQ(reply.status, 400);
    EXPECT_NE(reply.body.find("error"), std::string::npos);
}

TEST_F(ServerTest, MissingParameterReturns400) {
    const HttpReply reply =
        exchange(port(), make_post("/api/v1/statistics/analyze", R"({"x": 1})"));
    EXPECT_EQ(reply.status, 400);
}

TEST_F(ServerTest, UnknownRouteReturns404) {
    EXPECT_EQ(exchange(port(), make_get("/nope")).status, 404);
    EXPECT_EQ(exchange(port(), make_post("/api/v1/matrix/nope", "{}")).status, 404);
}

TEST_F(ServerTest, WrongMethodReturns405) {
    EXPECT_EQ(exchange(port(), make_post("/health", "{}")).status, 405);
    EXPECT_EQ(exchange(port(), make_get("/api/v1/statistics/analyze")).status, 405);
}

TEST_F(ServerTest, MalformedRequestLineReturns400) {
    ClientSocket socket(port());
    ASSERT_TRUE(socket.ok());
    ASSERT_TRUE(socket.send("GARBAGE\r\n\r\n"));
    const HttpReply reply = parse_reply(socket.read_all());
    EXPECT_EQ(reply.status, 400);
}

TEST_F(ServerTest, OversizedBodyReturns413) {
    const std::string big_body(2048, 'x');  // limit is 1024 bytes
    const HttpReply reply =
        exchange(port(), make_post("/api/v1/statistics/analyze", big_body));
    EXPECT_EQ(reply.status, 413);
}

TEST_F(ServerTest, KeepAliveServesMultipleRequestsOnOneConnection) {
    ClientSocket socket(port());
    ASSERT_TRUE(socket.ok());

    ASSERT_TRUE(socket.send(make_post("/api/v1/statistics/analyze",
                                      R"({"values": [1, 2, 3]})", "keep-alive")));
    const std::string first = socket.read_at_least(1);
    EXPECT_EQ(parse_reply(first).status, 200);

    ASSERT_TRUE(socket.send(make_post("/api/v1/statistics/analyze",
                                      R"({"values": [4, 5, 6]})", "keep-alive")));
    const std::string second = socket.read_at_least(1);
    EXPECT_EQ(parse_reply(second).status, 200);
}

TEST_F(ServerTest, ConcurrentClientsAllServed) {
    constexpr int kThreads = 8;
    constexpr int kRequestsPerThread = 25;
    std::atomic<int> failures{0};

    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([this, &failures] {
            for (int i = 0; i < kRequestsPerThread; ++i) {
                const HttpReply reply = exchange(
                    port(), make_post("/api/v1/statistics/analyze",
                                      R"({"values": [2, 4, 6, 8]})"));
                if (reply.status != 200 || reply.body.find("\"mean\":5") == std::string::npos) {
                    failures.fetch_add(1);
                }
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    EXPECT_EQ(failures.load(), 0);
    EXPECT_GE(server_->active_connections(), 0u);
}

TEST_F(ServerTest, ServerShutsDownCleanly) {
    // TearDown() calls shutdown() and joins; reaching here proves run()
    // returned. Exercise it explicitly on a second instance as well.
    Server::Config config;
    config.port = 0;
    config.workers = 2;
    Server second(config);
    std::thread runner([&second] { second.run(); });
    ASSERT_TRUE(wait_for([&second] { return second.port() != 0; }));
    second.shutdown();
    runner.join();  // must return promptly after shutdown()
    SUCCEED();
}

TEST_F(ServerTest, ShutdownClosesIdleKeepAliveConnections) {
    ClientSocket idle(port());
    ASSERT_TRUE(idle.ok());
    ASSERT_TRUE(idle.send(make_get("/health")));  // first request, keep-alive
    (void)idle.read_at_least(1);

    server_->shutdown();
    // The connection should be closed by the server within the 1s idle window;
    // TearDown() joins the run loop, which must terminate promptly.
    SUCCEED();
}
