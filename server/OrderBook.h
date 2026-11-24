#pragma once

#include <cstdint>
#include <map>
#include <list>
#include <unordered_map>
#include <algorithm>
#include "../common/Protocol.h"

struct Order {
    uint64_t order_id;
    uint64_t price;
    uint32_t quantity;
    Side side;
};

class OrderBook {
public:
    // Processes a new order, matching it against the opposite side if prices cross.
    // Calls on_exec(const ExecutionReport&) for every fill.
    template <typename Callback>
    void add_order(const NewOrder& req, Callback&& on_exec) {
        Order incoming{req.order_id, req.price, req.quantity, req.side};

        if (incoming.side == Side::Buy) {
            match_order(incoming, asks_, std::less_equal<uint64_t>{}, on_exec);
            if (incoming.quantity > 0) {
                rest_order(incoming, bids_);
            }
        } else {
            match_order(incoming, bids_, std::greater_equal<uint64_t>{}, on_exec);
            if (incoming.quantity > 0) {
                rest_order(incoming, asks_);
            }
        }
    }

    // Cancels an existing resting order in O(1) average time.
    // Returns true if found and cancelled, false otherwise.
    bool cancel_order(uint64_t order_id) {
        auto it = order_lookup_.find(order_id);
        if (it == order_lookup_.end()) {
            return false;
        }

        const OrderLocation& loc = it->second;
        if (loc.side == Side::Buy) {
            remove_from_book(loc, bids_);
        } else {
            remove_from_book(loc, asks_);
        }

        order_lookup_.erase(it);
        return true;
    }

private:
    struct OrderLocation {
        Side side;
        uint64_t price;
        std::list<Order>::iterator iter;
    };

    // Generic matching loop for both Buy and Sell sides
    template <typename BookType, typename PriceCheck, typename Callback>
    void match_order(Order& incoming, BookType& opposite_book, PriceCheck can_match, Callback&& on_exec) {
        while (incoming.quantity > 0 && !opposite_book.empty()) {
            auto best_level = opposite_book.begin();
            uint64_t best_price = best_level->first;

            // Stop if the best resting price doesn't cross our incoming price
            if (!can_match(best_price, incoming.price)) {
                break;
            }

            auto& queue = best_level->second;
            while (incoming.quantity > 0 && !queue.empty()) {
                Order& resting = queue.front();
                uint32_t trade_qty = std::min(incoming.quantity, resting.quantity);

                incoming.quantity -= trade_qty;
                resting.quantity -= trade_qty;

                // Report fill for the incoming order
                ExecutionReport incoming_exec{};
                incoming_exec.order_id = incoming.order_id;
                incoming_exec.exec_price = best_price; // Trades always execute at the resting price
                incoming_exec.exec_qty = trade_qty;
                incoming_exec.leaves_qty = incoming.quantity;
                on_exec(incoming_exec);

                // Report fill for the resting order
                ExecutionReport resting_exec{};
                resting_exec.order_id = resting.order_id;
                resting_exec.exec_price = best_price;
                resting_exec.exec_qty = trade_qty;
                resting_exec.leaves_qty = resting.quantity;
                on_exec(resting_exec);

                if (resting.quantity == 0) {
                    order_lookup_.erase(resting.order_id);
                    queue.pop_front();
                }
            }

            // Clean up empty price levels
            if (queue.empty()) {
                opposite_book.erase(best_level);
            }
        }
    }

    template <typename BookType>
    void rest_order(const Order& order, BookType& book) {
        auto& queue = book[order.price];
        queue.push_back(order);
        auto iter = std::prev(queue.end());
        order_lookup_[order.order_id] = OrderLocation{order.side, order.price, iter};
    }

    template <typename BookType>
    void remove_from_book(const OrderLocation& loc, BookType& book) {
        auto level_it = book.find(loc.price);
        if (level_it != book.end()) {
            level_it->second.erase(loc.iter);
            if (level_it->second.empty()) {
                book.erase(level_it);
            }
        }
    }

    std::map<uint64_t, std::list<Order>, std::greater<uint64_t>> bids_;
    std::map<uint64_t, std::list<Order>> asks_;
    std::unordered_map<uint64_t, OrderLocation> order_lookup_;
};