#include "../server/OrderBook.h"

#include <cassert>
#include <iostream>
#include <vector>

static NewOrder make_order(uint64_t id, uint64_t price, uint32_t qty, Side side) {
    NewOrder req{};
    req.order_id = id;
    req.price = price;
    req.quantity = qty;
    req.side = side;
    return req;
}

void test_resting_and_top_of_book() {
    OrderBook book;
    std::vector<ExecutionReport> reports;
    auto cb = [&](const ExecutionReport& r) { reports.push_back(r); };

    assert(book.best_bid() == 0);
    assert(book.best_ask() == 0);

    book.add_order(make_order(1, 10000, 10, Side::Buy), cb);
    book.add_order(make_order(2, 10100, 5, Side::Buy), cb);
    book.add_order(make_order(3, 10300, 8, Side::Sell), cb);
    book.add_order(make_order(4, 10200, 12, Side::Sell), cb);

    assert(reports.empty());
    assert(book.best_bid() == 10100);
    assert(book.best_ask() == 10200);
    std::cout << "[PASS] test_resting_and_top_of_book\n";
}

void test_price_time_priority_fifo() {
    OrderBook book;
    std::vector<ExecutionReport> reports;
    auto cb = [&](const ExecutionReport& r) { reports.push_back(r); };

    // Two sells at the same price; order 10 arrived first
    book.add_order(make_order(10, 10500, 5, Side::Sell), cb);
    book.add_order(make_order(11, 10500, 5, Side::Sell), cb);

    // Incoming buy for 5 must fill order 10, not 11
    book.add_order(make_order(12, 10500, 5, Side::Buy), cb);

    assert(reports.size() == 2);
    // Check that order 10 was filled and order 11 is still resting
    bool saw_order_10 = (reports[0].order_id == 10 || reports[1].order_id == 10);
    bool saw_order_12 = (reports[0].order_id == 12 || reports[1].order_id == 12);
    assert(saw_order_10 && saw_order_12);
    assert(reports[0].exec_price == 10500);
    assert(reports[0].exec_qty == 5);
    assert(reports[0].leaves_qty == 0);

    // Order 11 should still be alive on the book
    assert(book.best_ask() == 10500);
    assert(book.cancel_order(11) == true);
    assert(book.best_ask() == 0);
    std::cout << "[PASS] test_price_time_priority_fifo\n";
}

void test_partial_fill_and_multilevel_sweep() {
    OrderBook book;
    std::vector<ExecutionReport> reports;
    auto cb = [&](const ExecutionReport& r) { reports.push_back(r); };

    book.add_order(make_order(1, 10100, 10, Side::Sell), cb);
    book.add_order(make_order(2, 10200, 10, Side::Sell), cb);
    book.add_order(make_order(3, 10300, 10, Side::Sell), cb);

    // Buy 25 up to 10250: sweeps 10100 (10), 10200 (10), and rests 5 at 10250
    book.add_order(make_order(4, 10250, 25, Side::Buy), cb);

    assert(reports.size() == 4); // 2 fills x 2 sides each
    assert(book.best_bid() == 10250);
    assert(book.best_ask() == 10300);

    // Clean up remaining buy
    assert(book.cancel_order(4) == true);
    assert(book.best_bid() == 0);
    std::cout << "[PASS] test_partial_fill_and_multilevel_sweep\n";
}

void test_cancel_head_middle_tail_and_invalid() {
    OrderBook book;
    auto cb = [](const ExecutionReport&) {};

    // Three orders at the same price level (head=1, middle=2, tail=3)
    book.add_order(make_order(1, 10000, 10, Side::Buy), cb);
    book.add_order(make_order(2, 10000, 10, Side::Buy), cb);
    book.add_order(make_order(3, 10000, 10, Side::Buy), cb);

    // Cancel non-existent order
    assert(book.cancel_order(999) == false);

    // Cancel middle
    assert(book.cancel_order(2) == true);
    assert(book.cancel_order(2) == false); // Double cancel must fail
    assert(book.best_bid() == 10000);

    // Cancel head
    assert(book.cancel_order(1) == true);
    assert(book.best_bid() == 10000);

    // Cancel tail -> level and book become empty
    assert(book.cancel_order(3) == true);
    assert(book.best_bid() == 0);
    std::cout << "[PASS] test_cancel_head_middle_tail_and_invalid\n";
}

int main() {
    test_resting_and_top_of_book();
    test_price_time_priority_fifo();
    test_partial_fill_and_multilevel_sweep();
    test_cancel_head_middle_tail_and_invalid();

    std::cout << "\nAll OrderBook unit tests passed.\n";
    return 0;
}