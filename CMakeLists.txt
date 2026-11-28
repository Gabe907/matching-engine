cmake_minimum_required(VERSION 3.10)
project(MatchingEngine CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -march=native -Wall -Wextra -pthread")

include_directories(common)

add_executable(server 
    server/main.cpp
    common/TCPServer.cpp
    common/EventLoop.cpp
)
add_executable(client client/main.cpp)
add_executable(benchmark client/benchmark.cpp)
add_executable(udp_listener client/udp_listener.cpp)
add_executable(test_orderbook tests/test_orderbook.cpp)
add_executable(market_maker client/market_maker.cpp)
add_executable(arb_bot client/arb_bot.cpp)