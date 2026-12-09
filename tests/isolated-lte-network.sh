#!/bin/sh
# Network-plane regression with a veth uplink in place of hardware PPP.
set -eu
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
exec unshare --user --map-root-user --mount --net --fork sh -s <<'LAB'
set -eu
mount --make-rprivate /
mount -t tmpfs none /run
mkdir /run/lab
work=/run/lab
cleanup() {
    for pid in ${dhcp_pid:-} ${http_pid:-}; do
        kill "$pid" 2>/dev/null || :
        wait "$pid" 2>/dev/null || :
    done
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
ip netns add client
ip netns add uplink
ip link add lan type veth peer name eth0 netns client
ip link add wan type veth peer name eth0 netns uplink
ip addr add 198.18.0.1/24 dev lan
ip addr add 198.19.0.1/24 dev wan
ip link set lo up
ip link set lan up
ip link set wan up
for namespace in client uplink; do
    ip -n "$namespace" link set lo up
    ip -n "$namespace" link set eth0 up
done
ip -n uplink addr add 198.19.0.2/24 dev eth0
sysctl -qw net.ipv4.ip_forward=1

nft -f - <<'NFT'
table ip unoq_lab {
    chain forward {
        type filter hook forward priority filter; policy drop;
        iifname "lan" oifname "wan" ip saddr 198.18.0.0/24 ct state new,established accept
        iifname "wan" oifname "lan" ct state established,related accept
    }
    chain postrouting {
        type nat hook postrouting priority srcnat;
        oifname "wan" ip saddr 198.18.0.0/24 masquerade
    }
}
NFT

dnsmasq --no-daemon --conf-file=/dev/null --no-resolv --no-hosts \
    --interface=lan --bind-interfaces --dhcp-authoritative --no-ping \
    --log-dhcp --log-facility=- \
    --dhcp-range=198.18.0.10,198.18.0.20,255.255.255.0,1h \
    --dhcp-option=3,198.18.0.1 --dhcp-option=6,198.18.0.1 \
    --dhcp-leasefile="$work/leases" --address=/gateway.test/198.19.0.2 \
    >"$work/dnsmasq.log" 2>&1 &
dhcp_pid=$!

cat > "$work/lease" <<'LEASE'
#!/bin/sh
set -eu
if [ "$1" = bound ] || [ "$1" = renew ]; then
    test "$subnet" = 255.255.255.0
    test "$router" = 198.18.0.1
    test "$dns" = 198.18.0.1
    ip addr replace "$ip/24" dev "$interface"
    ip route replace default via "$router" dev "$interface"
fi
LEASE
chmod +x "$work/lease"
if ! ip netns exec client busybox udhcpc -f -n -q -t 4 -T 1 \
    -i eth0 -s "$work/lease"; then
    cat "$work/dnsmasq.log" >&2
    exit 1
fi
ip -n client route get 198.19.0.2 | grep -qw '198.18.0.1'
address=$(ip netns exec client dig +time=2 +tries=1 +short @198.18.0.1 gateway.test A)
test "$address" = 198.19.0.2

ip netns exec uplink python3 -u - "$work/ready" >"$work/http.log" 2>&1 <<'PY' &
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import sys

class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.end_headers()
        self.wfile.write(self.client_address[0].encode("ascii"))

with HTTPServer(("198.19.0.2", 8080), Handler) as server:
    Path(sys.argv[1]).touch()
    server.handle_request()
PY
http_pid=$!
for attempt in 1 2 3 4 5; do
    test ! -f "$work/ready" || break
    kill -0 "$http_pid"
    sleep 0.1
done
test -f "$work/ready" || { cat "$work/http.log" >&2; exit 1; }
source=$(ip netns exec client curl --noproxy '*' --fail --silent --show-error \
    --connect-timeout 1 --max-time 2 \
    "http://$address:8080/")
test "$source" = 198.19.0.1
wait "$http_pid"
http_pid=
printf '%s\n' 'Isolated LTE network: DHCP, DNS, routing, firewall and NAT PASS'
LAB
