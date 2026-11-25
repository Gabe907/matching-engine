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
    // Defaults: 131,072 max resting orders, 262,144 hash table slots (<= 50% load)
    OrderBook(size_t pool_capacity = 131072, size_t map_capacity = 262144)
        : pool_(pool_capacity), order_lookup_(map_capacity) {}

    template <typename Callback>
    void add_order(const NewOrder& req, Callback&& on_exec) {
        uint32_t remaining_qty = req.quantity;

        if (req.side == Side::Buy) {
            match_order(req.order_id, req.price, remaining_qty, asks_, std::less_equal<uint64_t>{}, on_exec);
            if (remaining_qty > 0) {
                rest_order(req.order_id, req.price, remaining_qty, Side::Buy, bids_);
            }
        } else {
            match_order(req.order_id, req.price, remaining_qty, bids_, std::greater_equal<uint64_t>{}, on_exec);
            if (remaining_qty > 0) {
                rest_order(req.order_id, req.price, remaining_qty, Side::Sell, asks_);
            }
        }
    }

    bool cancel_order(uint64_t order_id) {
        OrderNode* node = order_lookup_.find(order_id);
        if (!node) {
            return false;
        }

        if (node->side == Side::Buy) {
            remove_from_book(node, bids_);
        } else {
            remove_from_book(node, asks_);
        }

        order_lookup_.erase(order_id);
        pool_.deallocate(node);
        return true;
    }

private:
    template <typename BookType, typename PriceCheck, typename Callback>
    void match_order(uint64_t incoming_id, uint64_t incoming_price, uint32_t& remaining_qty,
                     BookType& opposite_book, PriceCheck can_match, Callback&& on_exec) {
        while (remaining_qty > 0 && !opposite_book.empty()) {
            auto best_level = opposite_book.begin();
            uint64_t best_price = best_level->first;

            if (!can_match(best_price, incoming_price)) {
                break;
            }

            PriceLevel& level = best_level->second;
            while (remaining_qty > 0 && !level.empty()) {
                OrderNode* resting = level.head;
                uint32_t trade_qty = std::min(remaining_qty, resting->quantity);

                remaining_qty -= trade_qty;
                resting->quantity -= trade_qty;

                ExecutionReport incoming_exec{};
                incoming_exec.order_id = incoming_id;
                incoming_exec.exec_price = best_price;
                incoming_exec.exec_qty = trade_qty;
                incoming_exec.leaves_qty = remaining_qty;
                on_exec(incoming_exec);

                ExecutionReport resting_exec{};
                resting_exec.order_id = resting->order_id;
                resting_exec.exec_price = best_price;
                resting_exec.exec_qty = trade_qty;
                resting_exec.leaves_qty = resting->quantity;
                on_exec(resting_exec);

                if (resting->quantity == 0) {
                    order_lookup_.erase(resting->order_id);
                    level.remove(resting);
                    pool_.deallocate(resting);
                }
            }

            if (level.empty()) {
                opposite_book.erase(best_level);
            }
        }
    }

    template <typename BookType>
    void rest_order(uint64_t order_id, uint64_t price, uint32_t quantity, Side side, BookType& book) {
        OrderNode* node = pool_.allocate();
        if (!node) {
            return; // Pool exhausted
        }
        node->order_id = order_id;
        node->price = price;
        node->quantity = quantity;
        node->side = side;

        book[price].push_back(node);
        order_lookup_.insert(order_id, node);
    }

    template <typename BookType>
    void remove_from_book(OrderNode* node, BookType& book) {
        auto level_it = book.find(node->price);
        if (level_it != book.end()) {
            level_it->second.remove(node);
            if (level_it->second.empty()) {
                book.erase(level_it);
            }
        }
    }

    OrderPool pool_;
    FlatOrderMap order_lookup_;
    std::map<uint64_t, PriceLevel, std::greater<uint64_t>> bids_;
    std::map<uint64_t, PriceLevel> asks_;
};