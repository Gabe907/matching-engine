#!/usr/bin/env bash
set -e

cleanup() {
    echo ""
    echo "Shutting down exchanges..."
    pkill -P $$ || true
    pkill server 2>/dev/null || true
    pkill market_maker 2>/dev/null || true
}
trap cleanup EXIT INT TERM

# Clear any leftover processes from a previous run
pkill server 2>/dev/null || true
pkill market_maker 2>/dev/null || true

./build/server --port 8080 --udp-port 9000 &
./build/server --port 8081 --udp-port 9001 &
sleep 1

python3 dashboard/server.py