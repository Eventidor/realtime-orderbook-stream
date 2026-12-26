#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_map>
#include <vector>

namespace lob {

enum class Side : uint8_t { Buy = 0, Sell = 1 };

struct Order {
    uint64_t id = 0;
    int64_t price = 0;   // Integer ticks (raw_price / tick_size)
    uint32_t qty = 0;
    Side side = Side::Buy;
    bool active = false;
    Order* prev = nullptr;
    Order* next = nullptr;
};

struct LimitLevel {
    Order* head = nullptr;
    Order* tail = nullptr;
    uint64_t total_qty = 0;
    uint32_t order_count = 0;

    void push_back(Order* o) noexcept;
    void remove(Order* o) noexcept;
    [[nodiscard]] bool empty() const noexcept {
        return head == nullptr && total_qty == 0;
    }
};

struct Trade {
    uint64_t taker_id = 0;
    uint64_t maker_id = 0;
    int64_t price = 0;
    uint32_t qty = 0;
};

struct LevelSummary {
    int64_t price = 0;
    uint64_t total_qty = 0;
    uint32_t order_count = 0;
};

class OrderBook {
public:
    explicit OrderBook(std::size_t max_orders = 1'000'000);

    // --- L3 Matching Engine Methods ---
    void add_limit(uint64_t id, Side side, int64_t price, uint32_t qty,
                   std::vector<Trade>& out_trades);
    [[nodiscard]] std::vector<Trade> add_limit(uint64_t id, Side side,
                                               int64_t price, uint32_t qty);
    bool cancel(uint64_t id);
    bool modify(uint64_t id, int64_t new_price, uint32_t new_qty,
                std::vector<Trade>& out_trades);

    // --- L2 Feed Synchronization Methods (REST Snapshot + WS Deltas) ---
    void clear() noexcept;
    void apply_level_delta(Side side, int64_t price_ticks, uint64_t total_qty_lots) noexcept;

    void set_last_update_id(uint64_t id) noexcept { last_update_id_ = id; }
    [[nodiscard]] uint64_t last_update_id() const noexcept { return last_update_id_; }

    // --- Queries ---
    [[nodiscard]] int64_t best_bid() const noexcept;
    [[nodiscard]] int64_t best_ask() const noexcept;
    [[nodiscard]] uint64_t best_bid_qty() const noexcept;
    [[nodiscard]] uint64_t best_ask_qty() const noexcept;
    [[nodiscard]] std::size_t active_orders() const noexcept { return id_to_slot_.size(); }

    [[nodiscard]] std::vector<LevelSummary> top_bids(std::size_t depth) const;
    [[nodiscard]] std::vector<LevelSummary> top_asks(std::size_t depth) const;

private:
    using BidMap = std::map<int64_t, LimitLevel, std::greater<int64_t>>;
    using AskMap = std::map<int64_t, LimitLevel, std::less<int64_t>>;

    template <typename BookMap>
    void match(uint64_t taker_id, int64_t limit_price, uint32_t& qty,
               BookMap& opp_book, std::vector<Trade>& out_trades);

    template <typename BookMap>
    void erase_from_book(BookMap& book, Order& o);

    [[nodiscard]] uint32_t alloc_slot();
    void free_slot(uint32_t slot) noexcept;

    BidMap bids_;
    AskMap asks_;
    std::vector<Order> pool_;
    std::vector<uint32_t> free_slots_;
    std::unordered_map<uint64_t, uint32_t> id_to_slot_;
    uint64_t last_update_id_ = 0;
};

} // namespace lob


