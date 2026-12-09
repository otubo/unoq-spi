#!/bin/sh
# Measure idle and loaded RTT to a test server on the same path.
set -eu
export LC_ALL=C

if [ "$#" -ne 2 ]; then
    printf 'Usage: %s HOST HTTP_TEST_FILE_URL\n' "$0" >&2
    exit 2
fi
host=$1
url=$2
work=$(mktemp -d)
load=
cleanup() {
    if [ -n "$load" ]; then
        kill "$load" 2>/dev/null || :
        wait "$load" 2>/dev/null || :
    fi
    rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
printf '%s\n' 'Idle RTT'
ping -n -c 10 -i 0.2 -w 8 -- "$host"

curl --noproxy '*' --fail --silent --show-error --max-time 8 \
    --output /dev/null --write-out '%{size_download} %{speed_download}\n' \
    -- "$url" >"$work/transfer" 2>"$work/error" &
load=$!
sleep 0.5
if ! kill -0 "$load" 2>/dev/null; then
    cat "$work/error" >&2
    printf 'Load finished too soon. Use a larger test file.\n' >&2
    exit 1
fi

printf '%s\n' 'Loaded RTT'
ping -n -c 10 -i 0.2 -w 6 -- "$host"
if ! kill -0 "$load" 2>/dev/null; then
    cat "$work/error" >&2
    printf 'Load did not span the RTT sample.\n' >&2
    exit 1
fi

rc=0
wait "$load" || rc=$?
load=
if [ "$rc" -ne 0 ] && [ "$rc" -ne 28 ]; then
    cat "$work/error" >&2
    exit "$rc"
fi
read -r bytes rate < "$work/transfer"
awk -v bytes="$bytes" -v rate="$rate" 'BEGIN {
    if (bytes <= 0 || rate <= 0) exit 1
    printf "DownloadedBytes=%s\nDownloadBytesPerSecond=%s\n", bytes, rate
}'
