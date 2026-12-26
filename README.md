# realtime-orderbook-stream

A zero-allocation **C++20 Limit Order Book (LOB)** and live WebSocket market-data engine. It combines an **L3 Price–Time (FIFO) matching core** with a **synchronized L2 order-book reconstructor**, live executed trade tape (`@aggTrade`), dynamic multi-currency FX conversion (`INR`, `USD`, `EUR`, `GBP`, `JPY`, etc.), and structured `.csv` tick export for quantitative research.

---

## Key Features

* **Zero-Allocation Hot Path (L3 Core):**
  * Pre-allocated flat object pool (`std::vector<Order>`) with an O(1) free-list—eliminating `new`/`delete` heap jitter during traffic bursts.
  * Intrusive doubly linked lists per price level (`LimitLevel`) for O(1) order insertion, FIFO matching, and arbitrary queue-position cancellation.
  * Fixed-point integer tick representation (`int64_t`) to prevent floating-point rounding drift.
  * Priority-preserving downward quantity modifications (`modify`), while size increases or price changes cancel and re-queue per exchange rules.
* **Synchronized Live Exchange Feed (L2 + Trade Tape):**
  * Connects over TLS WebSocket (`Boost.Beast` + `OpenSSL`) to combined `@depth@100ms` and `@aggTrade` streams.
  * Implements the **buffer-then-snapshot synchronization protocol**: buffers incoming WebSocket deltas while asynchronously fetching the REST depth snapshot, validates sequence continuity (`U <= lastUpdateId + 1 <= u`), and auto-resyncs on packet gaps.
* **Multi-Currency Conversion & Formatting:**
  * Dynamically fetches live USD spot FX rates and formats output with native symbols and regional grouping (e.g., Indian lakh/crore grouping `₹45,85,556.17` for `INR`, `$1,578.60` for `USD`, `€`, `£`, `¥`).
* **Quant Research CSV Recorder:**
  * Exports clean, unformatted numeric columns (`timestamp_ms`, `time_ist`, `event_type`, `side`, `bid_price`, `ask_price`, `spread`, `trade_price`, `trade_qty`, `total_value`) ready for `pandas`, `Polars`, or LibreOffice Calc.

---

## Architecture Overview

```text
                       ┌──────────────────────────────────┐
                       │   Exchange REST Depth Snapshot   │
                       │     (/api/v3/depth?limit=1000)   │
                       └────────────────┬─────────────────┘
                                        │ Async Bootstrap
                                        ▼
┌──────────────────────┐      ┌───────────────────┐      ┌──────────────────────┐
│ Exchange TLS WSS     │─────▶│  Sequence Sync &  │─────▶│  C++20 OrderBook     │
│ @depth@100ms         │      │  Gap Detector     │      │  - Pre-alloc Pool    │
│ @aggTrade            │      │  (U / u check)    │      │  - Intrusive Lists   │
└──────────────────────┘      └───────────────────┘      └──────────┬───────────┘
                                                                    │
                                                    ┌───────────────┴───────────────┐
                                                    ▼                               ▼
                                         ┌─────────────────────┐         ┌─────────────────────┐
                                         │  Live Terminal Tape │         │  CSV Tick Recorder  │
                                         │  (INR / USD / EUR)  │         │  (stocktest.csv)    │
                                         └─────────────────────┘         └─────────────────────┘
```

---

## Project Structure

```text
realtime-orderbook-stream/
├── order_book.hpp   # L3/L2 OrderBook, Order, LimitLevel, and Trade declarations
├── order_book.cpp   # Matching engine, intrusive list ops, and L2 delta application
├── ws_feed.cpp      # Boost.Beast TLS WebSocket + REST sync, FX rates, and CSV writer
├── Makefile         # Release (-O3), Debug (ASan/UBSan), and run targets
├── .gitignore       # Ignores compiled binaries, object files, and scratch CSV logs
└── README.md
```

---

## Prerequisites & Build

### Debian / Ubuntu / Kali Linux
```bash
sudo apt update && sudo apt install -y g++ make libboost-dev libssl-dev nlohmann-json3-dev
```

### Compile
```bash
# Optimized release build (-O3 -march=native)
make

# Debug build with AddressSanitizer & UndefinedBehaviorSanitizer
make debug
```

---

## Usage

```bash
./live_lob [SYMBOL] [CURRENCY] [MAX_EVENTS] [OUTPUT_FILE.csv] [DEPTH_LIMIT]
```

### Examples
```bash
# Stream BTCUSDT priced in INR (₹) indefinitely
./live_lob BTCUSDT INR

# Capture 100 live events (quotes + executed trades) in INR and save to CSV
./live_lob BTCUSDT INR 100 stocktest.csv

# Stream ETHUSDT in USD ($) for 500 events
./live_lob ETHUSDT USD 500 eth_ticks.csv

# Run via Makefile shortcuts
make run SYMBOL=SOLUSDT CCY=EUR LIMIT=200 OUT=sol_eur.csv
```

---

## Sample Terminal Output

```text
[0/3] Fetching FX rate from https://er-api.com...
[1/3] Connecting to WebSocket: data-stream.binance.vision:443/stream?streams=btcusdt@depth@100ms/btcusdt@aggTrade
[2/3] WS connected. Fetching REST snapshot: https://binance.vision
[3/3] SYNCED (lastUpdateId=106100794634)
BID: ₹45,85,556.17 (8.13765) | ASK: ₹45,85,557.10 (0.13204) | Spread: ₹0.93
[21:56:44.179] [Binance Spot | BTCUSDT] SOLD (Hit Bid) | Qty: 0.00041 @ ₹45,85,556.17 | Total: ₹1,880.08
[21:56:44.275] [Binance Spot | BTCUSDT] BOUGHT (Lifted Ask) | Qty: 0.00207 @ ₹45,85,557.10 | Total: ₹9,492.10
BID: ₹45,85,556.17 (7.90730) | ASK: ₹45,85,557.10 (0.12997) | Spread: ₹0.93
[DONE] Reached limit of 100 events. Saved CSV to stocktest.csv
```

---

## CSV Output Schema

| Column | Description |
| :--- | :--- |
| `timestamp_ms` | Exchange event/trade Unix epoch timestamp in milliseconds |
| `time_ist` | Local wall-clock timestamp (`HH:MM:SS.mmm`) |
| `event_type` | `BOOK` (order-book top-of-book quote update) or `TRADE` (executed market fill) |
| `venue` | Data source (`Binance Spot`) |
| `symbol` | Trading pair (e.g., `BTCUSDT`, `ETHUSDT`) |
| `side` | `BUY` (aggressor lifted ask), `SELL` (aggressor hit bid), or `QUOTE` (resting book state) |
| `currency` | Target quote currency (`INR`, `USD`, `EUR`, etc.) |
| `bid_price` / `bid_qty` | Best resting bid price and available quantity (`BOOK` rows) |
| `ask_price` / `ask_qty` | Best resting ask price and available quantity (`BOOK` rows) |
| `spread` | Best ask minus best bid (`BOOK` rows) |
| `trade_price` / `trade_qty` | Execution fill price and quantity (`TRADE` rows) |
| `total_value` | Notional value of the trade (`trade_price * trade_qty`) |

---

## Roadmap

- [ ] Replace `std::map` price levels with a flat tick-indexed array + bitset (`__builtin_ctzll`) for $O(1)$ best-bid/ask lookup.
- [ ] Add live Order-Book Imbalance (OBI) and volume-weighted microprice signals.
- [ ] Add a local WebSocket broadcaster (`ws://127.0.0.1:8765`) for real-time browser visualization.
- [ ] Add nanosecond latency benchmarking (`p50` / `p99` / `p99.9` per book update).
