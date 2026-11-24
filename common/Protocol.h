#pragma once

#include <cstdint>

enum class MsgType : uint8_t {
    NewOrder = 1,
    CancelOrder = 2,
    ExecutionReport = 3
};

enum class Side : uint8_t {
    Buy = 0,
    Sell = 1
};

#pragma pack(push, 1)

struct MsgHeader {
    uint16_t length; // Total message size in bytes (including this header)
    MsgType type;
};

struct NewOrder {
    MsgHeader header{sizeof(NewOrder), MsgType::NewOrder};
    uint64_t order_id;
    uint64_t price;    // Integer ticks (e.g., $100.50 -> 10050)
    uint32_t quantity;
    Side side;
};

struct CancelOrder {
    MsgHeader header{sizeof(CancelOrder), MsgType::CancelOrder};
    uint64_t order_id;
};

struct ExecutionReport {
    MsgHeader header{sizeof(ExecutionReport), MsgType::ExecutionReport};
    uint64_t order_id;
    uint64_t exec_price;
    uint32_t exec_qty;
    uint32_t leaves_qty; // Remaining unfilled quantity (0 = fully filled)
};

#pragma pack(pop)

// Sanity checks to guarantee zero compiler padding
static_assert(sizeof(MsgHeader) == 3, "MsgHeader must be 3 bytes");
static_assert(sizeof(NewOrder) == 24, "NewOrder must be 24 bytes");
static_assert(sizeof(CancelOrder) == 11, "CancelOrder must be 11 bytes");
static_assert(sizeof(ExecutionReport) == 27, "ExecutionReport must be 27 bytes");