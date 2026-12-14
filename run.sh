#!/usr/bin/env bash
set -e
cd "$(dirname "$0")"

command -v socat >/dev/null || { echo "socat не установлен: sudo apt install socat"; exit 1; }
command -v watch >/dev/null || { echo "watch не установлен: sudo apt install procps"; exit 1; }

git pull
cmake --preset default
cmake --build --preset default

if [ "$1" = "--clean" ]; then
    rm -f raw.log hourly.log daily.log
fi

SOCAT_PID=""
READER_PID=""
EMU_PID=""
cleanup() {
    kill $EMU_PID $READER_PID $SOCAT_PID 2>/dev/null || true
}
trap cleanup EXIT

socat pty,raw,echo=0,link=/tmp/ttyA pty,raw,echo=0,link=/tmp/ttyB &
SOCAT_PID=$!
for _ in $(seq 1 50); do
    [ -e /tmp/ttyA ] && [ -e /tmp/ttyB ] && break
    sleep 0.1
done

./build/reader /tmp/ttyB > /dev/null &
READER_PID=$!
sleep 0.5
./build/emulator /tmp/ttyA > /dev/null &
EMU_PID=$!

watch -n 1 -d 'for f in raw hourly daily; do echo "== $f"; cut -c1-23,27- $f.log; echo; done'