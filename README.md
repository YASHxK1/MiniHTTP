# MiniHTTP

A lightweight, multithreaded HTTP server written in modern C++20 that exposes
two quantitative computing tools through a REST API:

- **Statistical Analyzer** — descriptive statistics and distribution analysis
- **Matrix Calculator** — dense linear-algebra operations

Built directly on Linux POSIX sockets with a fixed thread pool. No networking
frameworks; the only external runtime dependency is `nlohmann/json`.

## Features

- Custom HTTP/1.1 server: request parsing, keep-alive, graceful shutdown
- Fixed-size thread pool (mutex + condition variable), one task per connection
- RAII end to end: sockets, worker threads, connection counters
- Configurable port, worker count and request-body limit
- Robust error handling: malformed requests, oversized bodies, bad parameters,
  singular matrices — malformed input never crashes the server
- GoogleTest suite covering the math, the HTTP layer and concurrent clients
- AddressSanitizer/UBSan and ThreadSanitizer build options, both passing clean

## Build

Requirements: Linux, CMake ≥ 3.20, a C++20 compiler (GCC ≥ 11 / Clang ≥ 14),
and network access on the first configure (dependencies are fetched automatically).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

Run:

```bash
./build/minihttp --port 8080 --workers 8 --max-body 1048576
```

| Option | Default | Description |
|---|---|---|
| `--port` | `8080` | TCP port to listen on (`0` = ephemeral) |
| `--workers` | hardware concurrency | thread pool size |
| `--max-body` | `1048576` | maximum request body size in bytes |

Run tests:

```bash
cd build && ctest --output-on-failure
```

Sanitizer builds:

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DMINIHTTP_ENABLE_ASAN=ON
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DMINIHTTP_ENABLE_TSAN=ON
```

## REST API

All request and response bodies are JSON. Errors use
`{"error": "<message>"}` with an appropriate status code
(400 invalid input, 404 unknown route, 405 wrong method,
413 body too large, 422 unprocessable, 500 internal).

### GET /health

```json
{"status": "ok", "uptime_seconds": 42, "workers": 8,
 "active_connections": 3, "version": "1.0.0"}
```

### POST /api/v1/statistics/analyze

```json
{"values": [10, 20, 30, 40, 50, 60]}
```

Returns `count`, `sum`, `mean`, `median`, `mode`, `minimum`, `maximum`,
`range`, `population_variance`, `sample_variance`, `population_stddev`,
`sample_stddev`.

- Summation uses Neumaier compensated summation, so datasets with large
  magnitude swings stay accurate.
- Variance is computed in a second pass around the mean (smaller squared
  terms, no naive sum-of-squares overflow); a genuine overflow is reported
  as an error instead of returning `inf`.
- `mode` lists **all** tied most-frequent values; when no value repeats the
  list is empty.
- For a single element, `sample_variance`/`sample_stddev` are mathematically
  undefined and returned as JSON `null`.

### POST /api/v1/statistics/distribution

Same input. Returns `q1`, `q2`, `q3`, `iqr`, `lower_fence`, `upper_fence`,
`outliers`, and `percentiles` (`p10`, `p25`, `p50`, `p75`, `p90`).

- **Percentile method:** linear interpolation between closest ranks
  ("Type 7", the NumPy default): for a sorted sample of size *n*,
  `rank = p/100 × (n − 1)` and the result is interpolated between the two
  neighbouring order statistics. Q2 therefore equals the median.
- **Outliers:** values outside `[q1 − 1.5·IQR, q3 + 1.5·IQR]`.

### Matrix endpoints

All matrix endpoints accept JSON matrices as arrays of equal-length rows.

| Endpoint | Input | Result |
|---|---|---|
| `/api/v1/matrix/add` | `{"a": [[…]], "b": [[…]]}` | matrix |
| `/api/v1/matrix/subtract` | `{"a": [[…]], "b": [[…]]}` | matrix |
| `/api/v1/matrix/multiply` | `{"a": [[…]], "b": [[…]]}` | matrix |
| `/api/v1/matrix/scalar-multiply` | `{"matrix": [[…]], "scalar": 2.5}` | matrix |
| `/api/v1/matrix/transpose` | `{"matrix": [[…]]}` | matrix |
| `/api/v1/matrix/determinant` | `{"matrix": [[…]]}` | number |
| `/api/v1/matrix/inverse` | `{"matrix": [[…]]}` | matrix |
| `/api/v1/matrix/trace` | `{"matrix": [[…]]}` | number |
| `/api/v1/matrix/identity` | `{"size": 3}` | matrix |
| `/api/v1/matrix/diagonal` | `{"matrix": [[…]]}` | array of numbers |

```bash
curl -s -X POST localhost:8080/api/v1/matrix/inverse \
     -d '{"matrix": [[4, 7], [2, 6]]}'
# {"result":[[0.6,-0.7],[-0.2,0.4]]}
```

Numerical notes:

- Determinant and inverse use **LU decomposition / Gauss-Jordan elimination
  with partial pivoting** — no hardcoded 2×2/3×3 formulas.
- Singular matrices are detected with a pivot tolerance of
  `1e-12 × max(1, max|aᵢⱼ|)`; `/inverse` answers **422** for such matrices,
  while `/determinant` of an exactly singular matrix returns `0`.
- Multiplication uses an i-k-j traversal (contiguous access on both operands)
  and skips zero factors.

## Architecture

```
src/
├── main.cpp         CLI parsing, route registration, signal handling
├── server.cpp       TCP accept loop, connection lifecycle, dispatch, routing
├── thread_pool.cpp  fixed worker set, mutex + condvar task queue
├── http.cpp         request parser, response serializer, status handling
├── statistics.cpp   compensated sums, percentiles, outlier fences
└── matrix.cpp       dense Matrix class, LU-based determinant/inverse
```

Key decisions:

- **One pool task per connection**, not per request: a connection's requests
  are served sequentially, which makes per-connection state trivial and
  handler thread-safety requirements obvious. Idle keep-alive connections are
  reaped with a configurable read timeout; the accept loop polls both the
  listener and a self-pipe used for async-signal-safe shutdown.
- **Routes are registered before `run()`** and only read afterwards, so
  dispatch needs no locking. Handlers receive a parsed request and return a
  response; parsing, framing and socket I/O never mix with application logic.
- **The math is stateless**, so it is inherently thread-safe; requests share
  nothing except the pool's task queue.
- The parser never reads past a complete request, so HTTP pipelining is
  tolerated, and `Transfer-Encoding` is rejected with 501 rather than
  mis-parsed.

## Testing

```bash
ctest --output-on-failure   # in the build directory
```

- `statistics_test` — normal/negative/duplicate/single/empty datasets,
  multi-mode behaviour, outlier detection, interpolation edge cases,
  compensated-summation cancellation (`+1e16, +1, −1e16`), overflow reporting
- `matrix_test` — known determinants/inverses, rectangular shapes, dimension
  mismatch throws, singular and non-square rejection, A·A⁻¹ = I precision
- `server_test` — a real server on an ephemeral port exercised over sockets:
  GET/POST, invalid JSON, 404/405/413, malformed request lines, keep-alive,
  8 concurrent clients × 25 requests, clean shutdown

Both the ASan+UBSan and TSan configurations pass the full suite with no
reports.

## Measured performance

Informal measurements on one machine (GCC 15 `-O2`, 4 workers, loopback
interface; `curl` client overhead included):

| Scenario | Time | Throughput |
|---|---|---|
| 1000 POSTs `/analyze`, 1 keep-alive connection | 103 ms | ~9,700 req/s |
| 1000 POSTs `/analyze`, 10 connections in parallel | 45 ms | ~22,000 req/s |
| 500 POSTs, new connection + curl process each | 4,081 ms | ~120 req/s |

The third row is dominated by `fork`/`exec` of curl and TCP connection setup,
not server work; keep-alive connections are therefore recommended for load.
All responses in every run were verified byte-for-byte. Numbers will vary by
machine; re-run to reproduce:

```bash
./build/minihttp --port 8080 --workers 4 &
URL=http://127.0.0.1:8080/api/v1/statistics/analyze
ARGS=(); for i in $(seq 1000); do ARGS+=("$URL"); done
time curl -s -d '{"values": [10, 20, 30, 40, 50, 60]}' "${ARGS[@]}" > /dev/null
```

