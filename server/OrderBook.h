#pragma once

#include <cstdint>
#include <cstddef>
#include <map>
#include <vector>
#include <algorithm>
#include "../common/Protocol.h"

struct OrderNode {
    uint64_t order_id = 0;
    uint64_t price = 0;
    uint32_t quantity = 0;
    Side side = Side::Buy;

    OrderNode* prev = nullptr;
    OrderNode* next = nullptr;
};

struct PriceLevel {
    OrderNode* head = nullptr;
    OrderNode* tail = nullptr;

    bool empty() const { return head == nullptr; }

    void push_back(OrderNode* node) {
        node->prev = tail;
        node->next = nullptr;
        if (tail) {
            tail->next = node;
        } else {
            head = node;
        }
        tail = node;
    }

    void remove(OrderNode* node) {
        if (node->prev) {
            node->prev->next = node->next;
        } else {
            head = node->next;
        }

        if (node->next) {
            node->next->prev = node->prev;
        } else {
            tail = node->prev;
        }

        node->prev = nullptr;
        node->next = nullptr;
    }
};

class OrderPool {
public:
    explicit OrderPool(size_t capacity) : pool_(capacity) {
        for (size_t i = 0; i + 1 < capacity; ++i) {
            pool_[i].next = &pool_[i + 1];
        }
        pool_[capacity - 1].next = nullptr;
        free_head_ = &pool_[0];
    }

    OrderNode* allocate() {
        if (!free_head_) {
            return nullptr;
        }
        OrderNode* node = free_head_;
        free_head_ = node->next;
        node->prev = nullptr;
        node->next = nullptr;
        return node;
    }

    void deallocate(OrderNode* node) {
        node->prev = nullptr;
        node->next = free_head_;
        free_head_ = node;
    }

private:
    std::vector<OrderNode> pool_;
    OrderNode* free_head_ = nullptr;
};

class FlatOrderMap {
public:
    // Capacity must be a power of 2
    explicit FlatOrderMap(size_t capacity)
        : slots_(capacity), mask_(capacity - 1) {}

    void insert(uint64_t key, OrderNode* val) {
        size_t idx = hash(key) & mask_;
        while (slots_[idx].val != nullptr) {
            if (slots_[idx].key == key) {
                slots_[idx].val = val;
                return;
            }
            idx = (idx + 1) & mask_;
        }
        slots_[idx].key = key;
        slots_[idx].val = val;
    }

    OrderNode* find(uint64_t key) const {
        size_t idx = hash(key) & mask_;
        while (slots_[idx].val != nullptr) {
            if (slots_[idx].key == key) {
                return slots_[idx].val;
            }
            idx = (idx + 1) & mask_;
        }
        return nullptr;
    }

    void erase(uint64_t key) {
        size_t idx = hash(key) & mask_;
        while (slots_[idx].val != nullptr) {
            if (slots_[idx].key == key) {
                size_t empty = idx;
                size_t curr = (idx + 1) & mask_;
                while (slots_[curr].val != nullptr) {
                    size_t ideal = hash(slots_[curr].key) & mask_;
                    if (((curr - ideal) & mask_) >= ((curr - empty) & mask_)) {
                        slots_[empty] = slots_[curr];
                        empty = curr;
                    }
                    curr = (curr + 1) & mask_;
                }
                slots_[empty].val = nullptr;
                return;
            }
            idx = (idx + 1) & mask_;
        }
    }

private:
    struct Slot {
        uint64_t key = 0;
        OrderNode* val = nullptr;
    };

    static size_t hash(uint64_t x) {
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    }

    std::vector<Slot> slots_;
    size_t mask_;
};

class OrderBook {
public:
    // Supports integer tick prices in [1, max_price - 1]
    OrderBook(size_t pool_capacity = 131072, size_t map_capacity = 262144, size_t max_price = 100000)
        : pool_(pool_capacity),
          order_lookup_(map_capacity),
          bids_(max_price),
          asks_(max_price),
          max_price_(max_price),
          best_bid_(0),
          best_ask_(max_price),
          bid_count_(0),
          ask_count_(0) {}

    template <typename Callback>
    void add_order(const NewOrder& req, Callback&& on_exec) {
        if (req.price == 0 || req.price >= max_price_) {
            return; // Out of supported tick range
        }

        uint32_t remaining_qty = req.quantity;

        if (req.side == Side::Buy) {
            match_buy(req.order_id, req.price, remaining_qty, on_exec);
            if (remaining_qty > 0) {
                rest_order(req.order_id, req.price, remaining_qty, Side::Buy);
            }
        } else {
            match_sell(req.order_id, req.price, remaining_qty, on_exec);
            if (remaining_qty > 0) {
                rest_order(req.order_id, req.price, remaining_qty, Side::Sell);
            }
        }
    }

    bool cancel_order(uint64_t order_id) {
        OrderNode* node = order_lookup_.find(order_id);
        if (!node) {
            return false;
        }

        uint64_t price = node->price;
        if (node->side == Side::Buy) {
            bids_[price].remove(node);
            --bid_count_;
            if (bid_count_ == 0) {
                best_bid_ = 0;
            } else if (price == best_bid_ && bids_[best_bid_].empty()) {
                while (best_bid_ > 0 && bids_[best_bid_].empty()) {
                    --best_bid_;
                }
            }
        } else {
            asks_[price].remove(node);
            --ask_count_;
            if (ask_count_ == 0) {
                best_ask_ = max_price_;
            } else if (price == best_ask_ && asks_[best_ask_].empty()) {
                while (best_ask_ < max_price_ && asks_[best_ask_].empty()) {
                    ++best_ask_;
                }
            }
        }

        order_lookup_.erase(order_id);
        pool_.deallocate(node);
        return true;
    }

    uint64_t best_bid() const { return best_bid_; }
    uint64_t best_ask() const { return best_ask_ == max_price_ ? 0 : best_ask_; }

private:
    template <typename Callback>
    void match_buy(uint64_t incoming_id, uint64_t incoming_price, uint32_t& remaining_qty, Callback&& on_exec) {
        while (remaining_qty > 0 && best_ask_ < max_price_ && best_ask_ <= incoming_price) {
            PriceLevel& level = asks_[best_ask_];
            match_level(incoming_id, best_ask_, remaining_qty, level, ask_count_, on_exec);

            if (level.empty()) {
                if (ask_count_ == 0) {
                    best_ask_ = max_price_;
                } else {
                    while (best_ask_ < max_price_ && asks_[best_ask_].empty()) {
                        ++best_ask_;
                    }
                }
            }
        }
    }

    template <typename Callback>
    void match_sell(uint64_t incoming_id, uint64_t incoming_price, uint32_t& remaining_qty, Callback&& on_exec) {
        while (remaining_qty > 0 && best_bid_ > 0 && best_bid_ >= incoming_price) {
            PriceLevel& level = bids_[best_bid_];
            match_level(incoming_id, best_bid_, remaining_qty, level, bid_count_, on_exec);

            if (level.empty()) {
                if (bid_count_ == 0) {
                    best_bid_ = 0;
                } else {
                    while (best_bid_ > 0 && bids_[best_bid_].empty()) {
                        --best_bid_;
                    }
                }
            }
        }
    }

    template <typename Callback>
    void match_level(uint64_t incoming_id, uint64_t exec_price, uint32_t& remaining_qty,
                     PriceLevel& level, size_t& opposite_count, Callback&& on_exec) {
        while (remaining_qty > 0 && !level.empty()) {
            OrderNode* resting = level.head;
            uint32_t trade_qty = std::min(remaining_qty, resting->quantity);

            remaining_qty -= trade_qty;
            resting->quantity -= trade_qty;

            ExecutionReport incoming_exec{};
            incoming_exec.order_id = incoming_id;
            incoming_exec.exec_price = exec_price;
            incoming_exec.exec_qty = trade_qty;
            incoming_exec.leaves_qty = remaining_qty;
            on_exec(incoming_exec);

            ExecutionReport resting_exec{};
            resting_exec.order_id = resting->order_id;
            resting_exec.exec_price = exec_price;
            resting_exec.exec_qty = trade_qty;
            resting_exec.leaves_qty = resting->quantity;
            on_exec(resting_exec);

            if (resting->quantity == 0) {
                order_lookup_.erase(resting->order_id);
                level.remove(resting);
                pool_.deallocate(resting);
                --opposite_count;
            }
        }
    }

    void rest_order(uint64_t order_id, uint64_t price, uint32_t quantity, Side side) {
        OrderNode* node = pool_.allocate();
        if (!node) {
            return;
        }
        node->order_id = order_id;
        node->price = price;
        node->quantity = quantity;
        node->side = side;

        if (side == Side::Buy) {
            bids_[price].push_back(node);
            ++bid_count_;
            if (price > best_bid_) {
                best_bid_ = price;
            }
        } else {
            asks_[price].push_back(node);
            ++ask_count_;
            if (price < best_ask_) {
                best_ask_ = price;
            }
        }

        order_lookup_.insert(order_id, node);
    }

    OrderPool pool_;
    FlatOrderMap order_lookup_;
    std::vector<PriceLevel> bids_;
    std::vector<PriceLevel> asks_;
    size_t max_price_;
    uint64_t best_bid_;
    uint64_t best_ask_;
    size_t bid_count_;
    size_t ask_count_;
};