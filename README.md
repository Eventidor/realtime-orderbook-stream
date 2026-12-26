cat << 'EOF' > README.md
# realtime-orderbook-stream

A low-latency **C++20 Limit Order Book (LOB)** and live WebSocket market-data engine. It pairs an **L3 Price–Time (FIFO) matching engine** with a **synchronized L2 order-book reconstructor**, live trade execution tape, dynamic multi-currency FX conversion (`INR`, `USD`, `EUR`, `GBP`, `JPY`, etc.), and structured `.csv` tick export.

## Features

- **Zero-Allocation Hot Path:** Pre-allocated `Order` object pool with an O(1) free-list and intrusive doubly linked lists per price level.
- **Exact Sequence Synchronization:** Buffers live WebSocket deltas (`@depth@100ms`) while asynchronously fetching the REST snapshot, validating sequence continuity (`U <= lastUpdateId + 1 <= u`), and auto-resyncing on gaps.
- **Live Trade Tape (`@aggTrade`):** Logs executed fills with millisecond timestamps and aggressor direction (`BOUGHT` vs. `SOLD`).
- **Multi-Currency Support:** Fetches live USD FX rates and formats output with regional grouping (e.g., `₹45,85,556.17` for `INR`, `$1,578.60` for `USD`).
- **CSV Tick Recorder:** Exports clean numeric columns (`timestamp_ms`, `time_ist`, `event_type`, `side`, `bid_price`, `ask_price`, `spread`, `trade_price`, `trade_qty`, `total_value`).

## Project Structure

```text
realtime-orderbook-stream/
├── order_book.hpp   # OrderBook, Order, LimitLevel, and Trade definitions
├── order_book.cpp   # FIFO matching engine and L2 delta synchronization
├── ws_feed.cpp      # Boost.Beast TLS WebSocket client, FX loader, and CSV writer
├── Makefile         # Release (-O3), Debug (ASan/UBSan), and run targets
└── README.md
```

## Build

Install dependencies (Debian / Ubuntu / Kali):
```bash
sudo apt update && sudo apt install -y g++ make libboost-dev libssl-dev nlohmann-json3-dev
```

Compile:
```bash
make          # Optimized release binary (./live_lob)
make debug    # Debug binary with AddressSanitizer & UBSan
```

## Usage

```bash
./live_lob [SYMBOL] [CURRENCY] [MAX_EVENTS] [OUTPUT_FILE.csv] [DEPTH_LIMIT]
```

Examples:
```bash
# Stream BTCUSDT in INR indefinitely
./live_lob BTCUSDT INR

# Capture 100 events in INR and save to CSV
./live_lob BTCUSDT INR 100 stocktest.csv

# Stream ETHUSDT in USD for 500 events
./live_lob ETHUSDT USD 500 eth_ticks.csv

# Run via Makefile
make run SYMBOL=SOLUSDT CCY=EUR LIMIT=200 OUT=sol_eur.csv
```

## Sample Output

```text
[0/3] Fetching FX rate from https://er-api.com...
[1/3] Connecting to WebSocket: data-stream.binance.vision:443/stream?streams=btcusdt@depth@100ms/btcusdt@aggTrade
[2/3] WS connected. Fetching REST snapshot: https://binance.vision
[3/3] SYNCED (lastUpdateId=106100794634)
BID: ₹45,85,556.17 (8.13765) | ASK: ₹45,85,557.10 (0.13204) | Spread: ₹0.93
[21:56:44.179] [Binance Spot | BTCUSDT] SOLD (Hit Bid) | Qty: 0.00041 @ ₹45,85,556.17 | Total: ₹1,880.08
[21:56:44.275] [Binance Spot | BTCUSDT] BOUGHT (Lifted Ask) | Qty: 0.00207 @ ₹45,85,557.10 | Total: ₹9,492.10
[DONE] Reached limit of 100 events. Saved CSV to stocktest.csv
```

## CSV Schema

| Column | Description |
| :--- | :--- |
| `timestamp_ms` | Unix epoch timestamp in milliseconds |
| `time_ist` | Local wall-clock time (`HH:MM:SS.mmm`) |
| `event_type` | `BOOK` (quote update) or `TRADE` (executed fill) |
| `venue` | Data source (`Binance Spot`) |
| `symbol` | Trading pair (e.g., `BTCUSDT`) |
| `side` | `BUY`, `SELL`, or `QUOTE` |
| `currency` | Quote currency (`INR`, `USD`, `EUR`, etc.) |
| `bid_price` / `bid_qty` | Best resting bid price and quantity (`BOOK` rows) |
| `ask_price` / `ask_qty` | Best resting ask price and quantity (`BOOK` rows) |
| `spread` | Best ask minus best bid (`BOOK` rows) |
| `trade_price` / `trade_qty` | Execution fill price and quantity (`TRADE` rows) |
| `total_value` | Trade notional value (`trade_price * trade_qty`) |
EOF

