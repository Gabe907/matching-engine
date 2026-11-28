import http.server
import json
import os
import queue
import re
import subprocess
import sys
import threading

clients = []
clients_lock = threading.Lock()
bots_started = False
bots_lock = threading.Lock()
procs = []

ARB_PATTERN = re.compile(
    r"\[ARB #(\d+)\] BUY (Ex[AB]) @ (\d+) \| SELL (Ex[AB]) @ (\d+) \| "
    r"Spread: \+(\d+) \| Latency: (\d+) us \| PnL: \$([\d\.-]+)"
)

def start_bots():
    global bots_started
    with bots_lock:
        if bots_started:
            return
        bots_started = True

    mm = subprocess.Popen(
        ["./build/market_maker"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    arb = subprocess.Popen(
        ["stdbuf", "-oL", "./build/arb_bot"],
        stdout=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    procs.extend([mm, arb])

    def read_arb():
        for line in arb.stdout:
            line = line.strip()
            print(line, flush=True)
            match = ARB_PATTERN.search(line)
            if not match:
                continue

            payload = json.dumps({
                "id": int(match.group(1)),
                "buy_ex": match.group(2),
                "buy_px": int(match.group(3)),
                "sell_ex": match.group(4),
                "sell_px": int(match.group(5)),
                "spread": int(match.group(6)),
                "latency_us": int(match.group(7)),
                "pnl": float(match.group(8)),
            })

            with clients_lock:
                for q in list(clients):
                    q.put(payload)

    threading.Thread(target=read_arb, daemon=True).start()

class DashboardHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        pass

    def do_GET(self):
        if self.path == "/":
            html_path = os.path.join(os.path.dirname(__file__), "index.html")
            with open(html_path, "rb") as f:
                content = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(content)))
            self.end_headers()
            self.wfile.write(content)
        elif self.path == "/events":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "keep-alive")
            self.end_headers()

            q = queue.Queue()
            with clients_lock:
                clients.append(q)

            # Browser is connected, now start the bots
            start_bots()

            try:
                while True:
                    data = q.get()
                    self.wfile.write(f"data: {data}\n\n".encode("utf-8"))
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                with clients_lock:
                    if q in clients:
                        clients.remove(q)
        else:
            self.send_error(404)

if __name__ == "__main__":
    server = http.server.ThreadingHTTPServer(("0.0.0.0", 3000), DashboardHandler)
    print("Waiting for browser at http://localhost:3000 ...", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        for p in procs:
            p.terminate()