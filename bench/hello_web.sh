#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PORT="${PORT:-8080}"
DURATION="${DURATION:-5s}"
CONCURRENCY="${CONCURRENCY:-16}"
# The load generator shares the box with the server; two workers avoids oversubscription.
export STONE_HTTP_WORKERS="${STONE_HTTP_WORKERS:-2}"
BIN="$ROOT/build/hello_web"
SRC="$ROOT/examples/hello_web.stone"

mkdir -p "$ROOT/build"
if [[ "$PORT" != "8080" ]]; then
    sed "s/bind_tcp(8080)/bind_tcp($PORT)/" "$SRC" > "$ROOT/build/hello_web_port.stone"
    SRC="$ROOT/build/hello_web_port.stone"
fi
"$ROOT/build/stonec" --release "$SRC" -o "$BIN"

SERVER_PID=""
cleanup() {
    if [[ -n "$SERVER_PID" ]]; then
        kill "$SERVER_PID" 2>/dev/null || true
        sleep 0.1
        kill -9 "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT

"$BIN" >"$ROOT/build/hello_web.log" 2>&1 &
SERVER_PID=$!

ready=0
for _ in $(seq 1 100); do
    if curl -fsS -o /dev/null --max-time 1 "http://127.0.0.1:$PORT/"; then
        ready=1
        break
    fi
    sleep 0.05
done
if [[ $ready -ne 1 ]]; then
    echo "server did not become ready on port $PORT" >&2
    exit 1
fi

# Verify the response body once before benchmarking.
body="$(curl -fsS --max-time 2 "http://127.0.0.1:$PORT/")"
if [[ "$body" != "Hello world, got /!" ]]; then
    echo "unexpected response: [$body]" >&2
    exit 1
fi

oha -z "$DURATION" -c "$CONCURRENCY" --no-tui --output-format json "http://127.0.0.1:$PORT/"
