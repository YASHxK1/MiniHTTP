#include <nlohmann/json.hpp>

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "matrix.hpp"
#include "server.hpp"
#include "statistics.hpp"

using json = nlohmann::json;
using http::HttpError;
using http::Request;
using http::Response;
using http::Server;

namespace {

Server* g_server_for_signals = nullptr;

extern "C" void handle_signal(int) {
    if (g_server_for_signals != nullptr) {
        g_server_for_signals->shutdown();  // async-signal-safe: one pipe write
    }
}

json parse_json_body(const Request& request) {
    if (request.body.empty()) {
        throw HttpError(400, "request body is required to be a JSON object");
    }
    try {
        return json::parse(request.body);
    } catch (const json::parse_error&) {
        throw HttpError(400, "request body is not valid JSON");
    }
}

std::vector<double> parse_values(const json& body) {
    auto it = body.find("values");
    if (it == body.end() || !it->is_array()) {
        throw HttpError(400, "missing required parameter 'values' (array of numbers)");
    }
    if (it->empty()) {
        throw HttpError(400, "'values' must not be empty");
    }
    std::vector<double> values;
    values.reserve(it->size());
    for (const auto& element : *it) {
        if (!element.is_number()) {
            throw HttpError(400, "'values' must contain only numbers");
        }
        const double value = element.get<double>();
        if (!std::isfinite(value)) {
            throw HttpError(400, "'values' must contain only finite numbers");
        }
        values.push_back(value);
    }
    return values;
}

/// Maximum number of matrix cells accepted per request (~32 MiB of doubles).
constexpr std::size_t kMaxMatrixCells = 4u * 1024 * 1024;

matrix::Matrix parse_matrix(const json& body, const char* key) {
    auto it = body.find(key);
    if (it == body.end()) {
        throw HttpError(400, std::string("missing required parameter '") + key + "'");
    }
    const json& matrix_json = *it;
    if (!matrix_json.is_array() || matrix_json.empty()) {
        throw HttpError(400, std::string("'") + key +
                                 "' must be a non-empty array of rows");
    }

    const std::size_t rows = matrix_json.size();
    std::size_t cols = 0;
    for (const auto& row : matrix_json) {
        if (!row.is_array() || row.empty()) {
            throw HttpError(400, std::string("every row of '") + key +
                                     "' must be a non-empty array");
        }
        if (cols == 0) {
            cols = row.size();
        } else if (row.size() != cols) {
            throw HttpError(400, std::string("all rows of '") + key +
                                     "' must have the same length");
        }
    }
    if (rows * cols > kMaxMatrixCells) {
        throw HttpError(413, "matrix exceeds the maximum supported size");
    }

    matrix::Matrix result(rows, cols);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            const json& cell = matrix_json[r][c];
            if (!cell.is_number()) {
                throw HttpError(400, std::string("'") + key +
                                         "' must contain only numbers");
            }
            const double value = cell.get<double>();
            if (!std::isfinite(value)) {
                throw HttpError(400, std::string("'") + key +
                                         "' must contain only finite numbers");
            }
            result.at(r, c) = value;
        }
    }
    return result;
}

json matrix_to_json(const matrix::Matrix& m) {
    json rows = json::array();
    for (std::size_t r = 0; r < m.rows(); ++r) {
        json row = json::array();
        for (std::size_t c = 0; c < m.cols(); ++c) {
            row.push_back(m.at(r, c));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

// ---------------------------------------------------------------- handlers

Response handle_health(Server& server, const Request&) {
    json body;
    body["status"] = "ok";
    body["uptime_seconds"] = server.uptime_seconds();
    body["workers"] = server.worker_count();
    body["active_connections"] = server.active_connections();
    body["version"] = "1.0.0";
    return Response::json(200, body.dump());
}

Response handle_analyze(const Request& request) {
    const auto result = stats::analyze(parse_values(parse_json_body(request)));
    json body;
    body["count"] = result.count;
    body["sum"] = result.sum;
    body["mean"] = result.mean;
    body["median"] = result.median;
    body["mode"] = result.mode;  // empty array when no value repeats
    body["minimum"] = result.minimum;
    body["maximum"] = result.maximum;
    body["range"] = result.range;
    body["population_variance"] = result.population_variance;
    body["sample_variance"] = result.sample_variance;   // null when count == 1
    body["population_stddev"] = result.population_stddev;
    body["sample_stddev"] = result.sample_stddev;       // null when count == 1
    return Response::json(200, body.dump());
}

Response handle_distribution(const Request& request) {
    const auto result = stats::distribution(parse_values(parse_json_body(request)));
    json body;
    body["q1"] = result.q1;
    body["q2"] = result.q2;
    body["q3"] = result.q3;
    body["iqr"] = result.iqr;
    body["lower_fence"] = result.lower_fence;
    body["upper_fence"] = result.upper_fence;
    body["outliers"] = result.outliers;
    json percentiles;
    const char* names[] = {"p10", "p25", "p50", "p75", "p90"};
    for (std::size_t i = 0; i < result.percentiles.size(); ++i) {
        percentiles[names[i]] = result.percentiles[i];
    }
    body["percentiles"] = std::move(percentiles);
    return Response::json(200, body.dump());
}

using MatrixOp = matrix::Matrix (*)(const matrix::Matrix&, const matrix::Matrix&);

Response handle_binary_matrix(MatrixOp operation, const Request& request) {
    const json body = parse_json_body(request);
    const matrix::Matrix result = operation(parse_matrix(body, "a"),
                                            parse_matrix(body, "b"));
    json out;
    out["result"] = matrix_to_json(result);
    return Response::json(200, out.dump());
}

Response handle_scalar_multiply(const Request& request) {
    const json body = parse_json_body(request);
    auto scalar_it = body.find("scalar");
    if (scalar_it == body.end() || !scalar_it->is_number()) {
        throw HttpError(400, "missing required parameter 'scalar' (number)");
    }
    const matrix::Matrix result =
        matrix::scalar_multiply(parse_matrix(body, "matrix"), scalar_it->get<double>());
    json out;
    out["result"] = matrix_to_json(result);
    return Response::json(200, out.dump());
}

Response handle_transpose(const Request& request) {
    const matrix::Matrix result = parse_matrix(parse_json_body(request), "matrix").transpose();
    json out;
    out["result"] = matrix_to_json(result);
    return Response::json(200, out.dump());
}

Response handle_determinant(const Request& request) {
    const matrix::Matrix m = parse_matrix(parse_json_body(request), "matrix");
    json out;
    out["result"] = m.determinant();
    return Response::json(200, out.dump());
}

Response handle_inverse(const Request& request) {
    const matrix::Matrix m = parse_matrix(parse_json_body(request), "matrix");
    try {
        const matrix::Matrix result = m.inverse();
        json out;
        out["result"] = matrix_to_json(result);
        return Response::json(200, out.dump());
    } catch (const std::runtime_error& e) {
        throw HttpError(422, e.what());
    }
}

Response handle_trace(const Request& request) {
    const matrix::Matrix m = parse_matrix(parse_json_body(request), "matrix");
    json out;
    out["result"] = m.trace();
    return Response::json(200, out.dump());
}

Response handle_identity(const Request& request) {
    const json body = parse_json_body(request);
    auto size_it = body.find("size");
    if (size_it == body.end() || !size_it->is_number_integer()) {
        throw HttpError(400, "missing required parameter 'size' (positive integer)");
    }
    const long long n = size_it->get<long long>();
    if (n < 1 || static_cast<unsigned long long>(n) * n > kMaxMatrixCells) {
        throw HttpError(400, "'size' must be a positive integer within supported limits");
    }
    json out;
    out["result"] = matrix_to_json(matrix::Matrix::identity(static_cast<std::size_t>(n)));
    return Response::json(200, out.dump());
}

Response handle_diagonal(const Request& request) {
    const matrix::Matrix m = parse_matrix(parse_json_body(request), "matrix");
    json out;
    out["result"] = m.diagonal();
    return Response::json(200, out.dump());
}

void print_usage(const char* program) {
    std::cout <<
        "MiniHTTP - C++20 quantitative computing server\n"
        "\n"
        "Usage: " << program << " [options]\n"
        "  --port <n>        TCP port to listen on (default 8080, 0 = ephemeral)\n"
        "  --workers <n>     thread pool size (default: hardware concurrency)\n"
        "  --max-body <n>    maximum request body size in bytes (default 1048576)\n"
        "  --help            show this message\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    Server::Config config;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto require_value = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "error: " << name << " requires a value\n";
                std::exit(2);
            }
            return argv[++i];
        };
        try {
            if (arg == "--port") {
                config.port = static_cast<std::uint16_t>(std::stoul(require_value("--port")));
            } else if (arg == "--workers") {
                config.workers = std::stoul(require_value("--workers"));
            } else if (arg == "--max-body") {
                config.max_body_size = std::stoul(require_value("--max-body"));
            } else if (arg == "--help" || arg == "-h") {
                print_usage(argv[0]);
                return 0;
            } else {
                std::cerr << "error: unknown option '" << arg << "'\n";
                print_usage(argv[0]);
                return 2;
            }
        } catch (const std::exception&) {
            std::cerr << "error: invalid value for " << arg << "\n";
            return 2;
        }
    }

    try {
        Server server(config);
        g_server_for_signals = &server;

        server.route("GET", "/health",
                     [&server](const Request& r) { return handle_health(server, r); });
        server.route("POST", "/api/v1/statistics/analyze", handle_analyze);
        server.route("POST", "/api/v1/statistics/distribution", handle_distribution);
        server.route("POST", "/api/v1/matrix/add", [](const Request& r) {
            return handle_binary_matrix(matrix::add, r);
        });
        server.route("POST", "/api/v1/matrix/subtract", [](const Request& r) {
            return handle_binary_matrix(matrix::subtract, r);
        });
        server.route("POST", "/api/v1/matrix/multiply", [](const Request& r) {
            return handle_binary_matrix(matrix::multiply, r);
        });
        server.route("POST", "/api/v1/matrix/scalar-multiply", handle_scalar_multiply);
        server.route("POST", "/api/v1/matrix/transpose", handle_transpose);
        server.route("POST", "/api/v1/matrix/determinant", handle_determinant);
        server.route("POST", "/api/v1/matrix/inverse", handle_inverse);
        server.route("POST", "/api/v1/matrix/trace", handle_trace);
        server.route("POST", "/api/v1/matrix/identity", handle_identity);
        server.route("POST", "/api/v1/matrix/diagonal", handle_diagonal);

        std::signal(SIGINT, handle_signal);
        std::signal(SIGTERM, handle_signal);

        std::cout << "MiniHTTP listening on port " << config.port << " with "
                  << server.worker_count() << " workers\n";
        server.run();  // blocks until SIGINT/SIGTERM
        std::cout << "MiniHTTP shut down cleanly\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << "\n";
        return 1;
    }
}
