#include "order_book.hpp"

#include <algorithm>
#include <stdexcept>
#include <type_traits>

namespace lob {

void LimitLevel::push_back(Order* o) noexcept {
    o->prev = tail;
    o->next = nullptr;
    if (tail != nullptr) {
        tail->next = o;
    } else {
        head = o;
    }
    tail = o;
    total_qty += o->qty;
    ++order_count;
}

void LimitLevel::remove(Order* o) noexcept {
    if (o->prev != nullptr) {
        o->prev->next = o->next;
    } else {
        head = o->next;
    }

    if (o->next != nullptr) {
        o->next->prev = o->prev;
    } else {
        tail = o->prev;
    }

    total_qty -= o->qty;
    --order_count;
    o->prev = nullptr;
    o->next = nullptr;
}

OrderBook::OrderBook(std::size_t max_orders) : pool_(max_orders) {
    free_slots_.reserve(max_orders);
    for (std::size_t i = max_orders; i > 0; --i) {
        free_slots_.push_back(static_cast<uint32_t>(i - 1));
    }
    id_to_slot_.reserve(max_orders);
}

void OrderBook::clear() noexcept {
    bids_.clear();
    asks_.clear();
    id_to_slot_.clear();
    free_slots_.clear();
    for (std::size_t i = pool_.size(); i > 0; --i) {
        pool_[i - 1].active = false;
        free_slots_.push_back(static_cast<uint32_t>(i - 1));
    }
    last_update_id_ = 0;
}

void OrderBook::apply_level_delta(Side side, int64_t price_ticks,
                                  uint64_t total_qty_lots) noexcept {
    if (side == Side::Buy) {
        if (total_qty_lots == 0) {
            bids_.erase(price_ticks);
        } else {
            auto& lvl = bids_[price_ticks];
            lvl.total_qty = total_qty_lots;
            lvl.order_count = 1; // Aggregated L2 feed
        }
    } else {
        if (total_qty_lots == 0) {
            asks_.erase(price_ticks);
        } else {
            auto& lvl = asks_[price_ticks];
            lvl.total_qty = total_qty_lots;
            lvl.order_count = 1;
        }
    }
}

void OrderBook::add_limit(uint64_t id, Side side, int64_t price, uint32_t qty,
                          std::vector<Trade>& out_trades) {
    if (qty == 0 || id_to_slot_.contains(id)) {
        return;
    }

    if (side == Side::Buy) {
        match(id, price, qty, asks_, out_trades);
    } else {
        match(id, price, qty, bids_, out_trades);
    }

    if (qty > 0) {
        const uint32_t slot = alloc_slot();
        Order& o = pool_[slot];
        o = Order{id, price, qty, side, true, nullptr, nullptr};
        id_to_slot_.emplace(id, slot);

        if (side == Side::Buy) {
            bids_[price].push_back(&o);
        } else {
            asks_[price].push_back(&o);
        }
    }
}

std::vector<Trade> OrderBook::add_limit(uint64_t id, Side side, int64_t price,
                                        uint32_t qty) {
    std::vector<Trade> trades;
    add_limit(id, side, price, qty, trades);
    return trades;
}

bool OrderBook::cancel(uint64_t id) {
    const auto it = id_to_slot_.find(id);
    if (it == id_to_slot_.end()) {
        return false;
    }

    const uint32_t slot = it->second;
    Order& o = pool_[slot];
    id_to_slot_.erase(it);

    if (o.side == Side::Buy) {
        erase_from_book(bids_, o);
    } else {
        erase_from_book(asks_, o);
    }

    free_slot(slot);
    return true;
}

bool OrderBook::modify(uint64_t id, int64_t new_price, uint32_t new_qty,
                       std::vector<Trade>& out_trades) {
    const auto it = id_to_slot_.find(id);
    if (it == id_to_slot_.end()) {
        return false;
    }

    if (new_qty == 0) {
        return cancel(id);
    }

    Order& o = pool_[it->second];
    const Side side = o.side;

    if (o.price == new_price && new_qty <= o.qty) {
        const uint32_t delta = o.qty - new_qty;
        o.qty = new_qty;
        if (side == Side::Buy) {
            bids_[o.price].total_qty -= delta;
        } else {
            asks_[o.price].total_qty -= delta;
        }
        return true;
    }

    cancel(id);
    add_limit(id, side, new_price, new_qty, out_trades);
    return true;
}

int64_t OrderBook::best_bid() const noexcept {
    return bids_.empty() ? 0 : bids_.begin()->first;
}

int64_t OrderBook::best_ask() const noexcept {
    return asks_.empty() ? 0 : asks_.begin()->first;
}

uint64_t OrderBook::best_bid_qty() const noexcept {
    return bids_.empty() ? 0 : bids_.begin()->second.total_qty;
}

uint64_t OrderBook::best_ask_qty() const noexcept {
    return asks_.empty() ? 0 : asks_.begin()->second.total_qty;
}

std::vector<LevelSummary> OrderBook::top_bids(std::size_t depth) const {
    std::vector<LevelSummary> out;
    out.reserve(std::min(depth, bids_.size()));
    for (const auto& [price, lvl] : bids_) {
        if (out.size() >= depth) break;
        out.push_back({price, lvl.total_qty, lvl.order_count});
    }
    return out;
}

std::vector<LevelSummary> OrderBook::top_asks(std::size_t depth) const {
    std::vector<LevelSummary> out;
    out.reserve(std::min(depth, asks_.size()));
    for (const auto& [price, lvl] : asks_) {
        if (out.size() >= depth) break;
        out.push_back({price, lvl.total_qty, lvl.order_count});
    }
    return out;
}

template <typename BookMap>
void OrderBook::match(uint64_t taker_id, int64_t limit_price, uint32_t& qty,
                      BookMap& opp_book, std::vector<Trade>& out_trades) {
    auto can_cross = [&](int64_t book_price) noexcept -> bool {
        if constexpr (std::is_same_v<BookMap, AskMap>) {
            return book_price <= limit_price;
        } else {
            return book_price >= limit_price;
        }
    };

    while (qty > 0 && !opp_book.empty()) {
        auto lvl_it = opp_book.begin();
        const int64_t lvl_price = lvl_it->first;
        if (!can_cross(lvl_price)) {
            break;
        }

        LimitLevel& level = lvl_it->second;
        while (qty > 0 && level.head != nullptr) {
            Order* maker = level.head;
            const uint32_t fill = std::min(qty, maker->qty);
            out_trades.push_back({taker_id, maker->id, lvl_price, fill});

            qty -= fill;
            maker->qty -= fill;
            level.total_qty -= fill;

            if (maker->qty == 0) {
                const uint64_t maker_id = maker->id;
                level.remove(maker);

                const auto slot_it = id_to_slot_.find(maker_id);
                if (slot_it != id_to_slot_.end()) {
                    const uint32_t slot = slot_it->second;
                    id_to_slot_.erase(slot_it);
                    free_slot(slot);
                }
            }
        }

        if (level.empty()) {
            opp_book.erase(lvl_it);
        }
    }
}

template <typename BookMap>
void OrderBook::erase_from_book(BookMap& book, Order& o) {
    const auto lvl_it = book.find(o.price);
    if (lvl_it == book.end()) {
        return;
    }
    lvl_it->second.remove(&o);
    if (lvl_it->second.empty()) {
        book.erase(lvl_it);
    }
}

uint32_t OrderBook::alloc_slot() {
    if (free_slots_.empty()) {
        throw std::runtime_error("OrderBook capacity exceeded");
    }
    const uint32_t slot = free_slots_.back();
    free_slots_.pop_back();
    return slot;
}

void OrderBook::free_slot(uint32_t slot) noexcept {
    pool_[slot].active = false;
    free_slots_.push_back(slot);
}

} // namespace lob


