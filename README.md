# Low-Latency C++ Matching Engine & Multi-Exchange Arbitrage Simulator

A high-performance C++ limit order book (LOB) matching engine and dual-exchange arbitrage simulator built for Linux. The project combines a cache-optimized, single-threaded matching engine capable of **32.1M orders/sec** with a full distributed trading simulation featuring TCP order entry, UDP market data feeds, a market-making bot, an `epoll`-based arbitrage bot, and a live browser-based Server-Sent Events (SSE) monitor.

---

## Performance & Optimization Progression

All benchmarks were executed over Linux loopback TCP inside Docker (`./build/benchmark`) using a binary wire protocol. Latency measures full round-trip time (RTT) from client `send()` to receiving the `ExecutionReport`.

| Optimization Stage | Throughput (200k orders) | Deep-Book Stress (10k resting) | RTT Latency (p50 / p99) |
| :--- | :--- | :--- | :--- |
| **1. Baseline** (`std::map` + heap allocations) | 22.5M orders/sec | 13.6M ops/sec | 4.79 us / 9.88 us |
| **2. Custom Memory** (`OrderPool` + `FlatOrderMap`) | 23.9M orders/sec | 17.4M ops/sec (+28%) | 4.79 us / 10.17 us |
| **3. Contiguous Book** (`std::vector<PriceLevel>`) | **32.1M orders/sec (+43%)** | **20.1M ops/sec (+48%)** | 4.83 us / 11.88 us |

### Profiling with `perf` & FlameGraphs

Using Linux `perf` and Brendan Gregg's FlameGraph tools, bottlenecks were iteratively identified and eliminated from the matching hot path:

* **Eliminated heap churn:** Replaced per-order `malloc`/`free` calls with a pre-allocated `OrderPool` and intrusive doubly-linked lists per price level.
* **Eliminated pointer chasing in lookups:** Replaced `std::unordered_map` with a flat, open-addressing `FlatOrderMap` for O(1) order cancellations and lookups.
* **Eliminated red-black tree traversal:** Replaced `std::map<uint64_t, PriceLevel>` with contiguous `std::vector<PriceLevel>` arrays indexed directly by price, drastically improving L1/L2 cache locality during deep-book sweeps.

| Baseline (`flamegraph_baseline.svg`) | Final Optimized (`flamegraph_final.svg`) |
| :---: | :---: |
| ![Baseline FlameGraph](docs/flamegraph_baseline.svg) | ![Final FlameGraph](docs/flamegraph_final.svg) |

---

## System Architecture

The simulator runs two independent matching engine instances (**Exchange A** and **Exchange B**), a liquidity-providing market maker, an arbitrage bot, and a lightweight Python SSE dashboard.

```text
                       +-----------------------+
                       |     market_maker      |
                       | (Dual-Venue Quoting)  |
                       +-----------+-----------+
                                   |
                         TCP Orders (8080 / 8081)
                      +------------+------------+
                      |                         |
                      v                         v
         +------------+-----------+ +-----------+------------+
         |      Exchange A        | |      Exchange B        |
         |  TCP :8080 | UDP :9000 | |  TCP :8081 | UDP :9001 |
         +------------+-----------+ +-----------+------------+
                      |                         |
            UDP Market Data           UDP Market Data
             (Top-of-Book)             (Top-of-Book)
                      |                         |
                      +------------+------------+
                                   |
                                   v
                       +-----------+-----------+
                       |        arb_bot        |
                       |   (epoll Event Loop)  |
                       +-----------+-----------+
                                   |
                        stdout -> SSE Stream
                                   v
                       +-----------+-----------+
                       |  dashboard/server.py  |
                       |  http://localhost:3000|
                       +-----------------------+
```

### Core Components

* **Matching Engine (`server/`):** Single-threaded, non-blocking `epoll` TCP server supporting Limit Orders, Cancellations, Price-Time Priority (FIFO) matching, and real-time UDP Top-of-Book market data publishing.
* **Wire Protocol (`common/Protocol.h`):** Fixed-size, packed binary structs (`OrderMessage`, `ExecutionReport`, `MarketDataUpdate`) with zero serialization overhead.
* **Market Maker (`client/market_maker.cpp`):** Continuously quotes bids and asks across Exchange A and Exchange B with slight random-walk divergence to create realistic cross-exchange arbitrage opportunities.
* **Arbitrage Bot (`client/arb_bot.cpp`):** Multiplexes both UDP feeds via `epoll`. When a crossed book is detected (`ExA Ask < ExB Bid` or vice versa), it immediately fires dual TCP orders to capture the spread and logs real-time PnL and tick-to-trade latency.
* **Live Dashboard (`dashboard/`):** Zero-dependency Python HTTP/SSE server (`server.py`) and browser UI (`index.html`). The server holds bot execution until the browser connects to `http://localhost:3000`, streaming live trades, cumulative PnL, and tick-to-trade latency from trade `#1`.

---

## Understanding the Latency Numbers

This repository reports two distinct latency metrics that measure different layers of the stack:

1. **Matching Engine Benchmark (~4.8 us p50 RTT):** Measured under continuous load in `./build/benchmark`. CPU frequencies remain boosted and `OrderBook` data structures stay hot in L1/L2 cache, demonstrating the raw performance of the C++ engine over loopback TCP.
2. **Dashboard Bot Tick-to-Trade (~44 us avg):** Measured strictly inside `arb_bot.cpp` from the moment `recvfrom()` returns a UDP tick until both TCP `send()` calls complete. Because `market_maker` ticks every 50 ms, `arb_bot` sleeps in `epoll_wait` between ticks. This ~44 us figure reflects real-world OS thread wake-up, context switching, cold instruction caches, two kernel TCP syscalls, and Docker VM loopback overhead—not matching engine latency.

---

## Quick Start (Docker)

### 1. Build and Launch the Container

```bash
docker build -t matching-engine-dev .
docker run -it --rm -p 3000:3000 -v "$(pwd)":/app matching-engine-dev bash
```

### 2. Compile the C++ Binaries

Inside the container:

```bash
mkdir -p build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
make -j$(nproc)
cd ..
```

### 3. Run the Live Arbitrage Simulator & Dashboard

Use the included startup script, which launches both exchanges, starts the SSE dashboard server, and automatically cleans up background processes on `Ctrl+C`:

```bash
./run.sh
```

Open **`http://localhost:3000`** in your browser. The simulation bots automatically launch the moment the dashboard connects.

### 4. Run the Raw Engine Benchmarks

To reproduce the throughput and RTT latency benchmarks against a standalone exchange instance:

```bash
./build/server &
SERVER_PID=$!
sleep 0.5
./build/benchmark
kill $SERVER_PID
```

### 5. Profiling with `perf` (Optional)

To capture hardware performance counters and regenerate FlameGraphs, start the container with `--privileged`:

```bash
docker run -it --rm --privileged -v "$(pwd)":/app matching-engine-dev bash
```

---

## Project Structure

```text
matching-engine/
├── server/
│   ├── main.cpp             # epoll TCP/UDP exchange server
│   └── OrderBook.h          # Contiguous LOB, OrderPool, FlatOrderMap
├── client/
│   ├── benchmark.cpp        # RTT latency, throughput, and deep-book stress tests
│   ├── market_maker.cpp     # Dual-exchange liquidity provider
│   ├── arb_bot.cpp          # epoll-based cross-exchange arbitrage bot
│   └── main.cpp             # Interactive CLI test client
├── common/
│   ├── EventLoop.{h,cpp}    # Non-blocking epoll wrapper
│   ├── TCPServer.{h,cpp}    # Socket setup and connection management
│   ├── ConnectionBuffer.h   # Framed binary stream buffering
│   └── Protocol.h           # Packed binary wire messages
├── dashboard/
│   ├── server.py            # Python SSE server and bot lifecycle manager
│   └── index.html           # Live arbitrage tape and metrics UI
├── tests/                   # Unit tests for OrderBook matching logic
├── Dockerfile               # Ubuntu 24.04 build, perf, FlameGraph, and Python3 env
├── CMakeLists.txt           # CMake build configuration
└── run.sh                   # One-command stack launcher with trap cleanup
```

---

## Future Improvements

* **Lock-Free Multi-Threaded UDP Publisher:** Decouple market data publishing from the matching thread using a lock-free Single-Producer Single-Consumer (SPSC) ring buffer. This isolates the matching hot path from `sendto()` kernel syscalls and network jitter under heavy burst loads.
* **Busy-Polling & CPU Pinning:** Replace `epoll_wait` in `arb_bot` with a busy-polling loop pinned to a dedicated core (`sched_setaffinity`) to eliminate OS wake-up and cold-cache latency penalties.
* **Kernel Bypass:** Port networking to DPDK or Solarflare OpenOnload on bare-metal Linux to bypass the kernel TCP/IP stack entirely for sub-microsecond tick-to-trade execution.