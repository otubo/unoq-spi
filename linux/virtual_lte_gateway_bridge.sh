#!/bin/bash
set -euo pipefail

HOME_USER="$1"
SEQ="${2:-}"
REPO="$HOME_USER/unoq-spi"
W="$HOME_USER/unoq-builds/uart-stream-experiment"

A="unoq-lte-client-$$"
B="unoq-lte-network-$$"
TAG="unoq-lte-demo-$$"

fail() {
    echo "PREFLIGHT FAILED: $*" >&2
    exit 1
}

CONNECT="/usr/sbin/chat -v -s -f $REPO/linux/unoq-modem.chat"
if [[ -n ${UNOQ_APN:-} ]]; then
    [[ $UNOQ_APN =~ ^[a-zA-Z0-9.-]{1,100}$ ]] || fail "Invalid APN"
    printf -v CONNECT '%q %q' "$REPO/scripts/unoq-modem-chat" "$UNOQ_APN"
fi

exec 9>/run/lock/unoq-gateway.lock
flock -n 9 || fail "Gateway already running"

test -c /dev/ppp || fail "PPP device unavailable"
test ! -e /dev/unoq-modem || fail "Modem device already exists"
test ! -L /dev/unoq-modem || fail "Stale modem symlink"
test "$(cat /sys/class/net/usb0/carrier)" = 1 || fail "USB carrier down"
test "$(cat /proc/sys/net/ipv4/ip_forward)" = 1 || fail "IP forwarding disabled"

ip -4 addr show usb0 | grep -qw '10.77.0.1/24' ||
    fail "USB IPv4 address missing"

ip route get 1.1.1.1 | grep -qw wlan0 ||
    fail "Unexpected default uplink"

systemctl is-active --quiet usb-dhcp.service ||
    fail "USB DHCP service inactive"

for DEV in uqbr0 uqcli0 uqcli1 uqwan0 uqwan1; do
    if ip link show "$DEV" >/dev/null 2>&1; then
        fail "Residual interface: $DEV"
    fi
done

if ip netns list | grep -E '^unoq-lte-(client|network)-'; then
    fail "Residual gateway namespaces"
fi

if nft list table ip unoq_demo_nat >/dev/null 2>&1; then
    fail "Residual gateway NAT table"
fi

RULES=$(nft list chain inet unoq_router forward) ||
    fail "Original firewall unavailable"

if grep -q 'unoq-lte-demo-' <<< "$RULES"; then
    fail "Residual gateway firewall rules"
fi

echo "GATEWAY PREFLIGHT: PASS"

modprobe bridge

D=$(mktemp -d)

cleanup() {
    RC=$?
    trap - EXIT
    trap '' HUP INT TERM
    set +e

    echo "=== FINAL COUNTERS ==="

    ip -n "$A" -s link show ppp0
    ip -n "$B" -s link show ppp0
    ip netns exec "$A" nft list ruleset
    ip netns exec "$B" nft list ruleset

    nft list table ip unoq_demo_nat

    echo "=== ORDERED CLEANUP ==="

    ip -n "$A" link set usb0 down 2>/dev/null

    echo "=== STOPPING DHCP AND PPP ==="

    for PID in ${PH:-} ${PA:-} ${PB:-}; do
        kill -TERM "$PID" 2>/dev/null
    done

    for PID in ${PH:-} ${PA:-} ${PB:-}; do
        wait "$PID" 2>/dev/null
    done

    echo "=== DRAINING HARDWARE RELAY ==="

    if [[ -n ${PR:-} ]]; then
        kill -TERM "$PR" 2>/dev/null
        wait "$PR" || RC=1
    fi

    echo "=== DRAINING UART TRANSPORT ==="

    if [[ -n ${PD:-} ]]; then
        kill -TERM "$PD" 2>/dev/null
        wait "$PD" || RC=1
    fi

    echo "=== RESTORING NETWORK RESOURCES ==="

    if [[ -L /sys/class/net/usb0/master ]]; then
        MASTER=$(basename "$(readlink /sys/class/net/usb0/master)")

        if [[ "$MASTER" == uqbr0 ]]; then
            ip link set usb0 nomaster || RC=1
        else
            echo "Unexpected USB bridge master: $MASTER"
            RC=1
        fi
    fi

    for DEV in uqcli0 uqbr0 uqwan0; do
        if ip link show "$DEV" >/dev/null 2>&1; then
            ip link del "$DEV" || RC=1
        fi
    done

    for NS in "$A" "$B"; do
        if ip netns list | awk '{print $1}' | grep -Fxq "$NS"; then
            ip netns del "$NS" || RC=1
        fi
    done

    for H in $(nft -a list chain inet unoq_router forward |
        awk -v tag="$TAG" 'index($0, tag) {print $NF}'); do
        nft delete rule inet unoq_router forward handle "$H" || RC=1
    done

    if nft list table ip unoq_demo_nat >/dev/null 2>&1; then
        nft delete table ip unoq_demo_nat || RC=1
    fi

    if [[ ${DHCP_STOPPED:-0} == 1 ]]; then
        ip addr replace 10.77.0.1/24 dev usb0 || RC=1
        ip link set usb0 up || RC=1

        echo disconnect > /sys/class/udc/4e00000.usb/soft_connect || RC=1
        sleep 2
        echo connect > /sys/class/udc/4e00000.usb/soft_connect || RC=1
        sleep 2

        ip addr replace 10.77.0.1/24 dev usb0 || RC=1
        systemctl restart usb-dhcp.service || RC=1
    fi

    echo "=== VERIFYING NETWORK RESTORATION ==="

    NETWORK_OK=1

    for DEV in uqbr0 uqcli0 uqwan0; do
        if ip link show "$DEV" >/dev/null 2>&1; then
            NETWORK_OK=0
        fi
    done

    if ip netns list | grep -E "^($A|$B)( |$)"; then
        NETWORK_OK=0
    fi

    if nft list table ip unoq_demo_nat >/dev/null 2>&1; then
        NETWORK_OK=0
    fi

    if nft list chain inet unoq_router forward | grep -q "$TAG"; then
        NETWORK_OK=0
    fi

    test ! -L /sys/class/net/usb0/master || NETWORK_OK=0
    ip -4 addr show usb0 | grep -qw '10.77.0.1/24' || NETWORK_OK=0
    systemctl is-active --quiet usb-dhcp.service || NETWORK_OK=0

    if [[ "$NETWORK_OK" == 1 ]]; then
        echo "NETWORK RESTORATION: PASS"
    else
        echo "NETWORK RESTORATION: FAIL"
        RC=1
    fi

    for LOG in "$D"/*.log; do
        if [[ -f "$LOG" ]]; then
            echo "=== $(basename "$LOG") ==="
            tail -60 "$LOG"
        fi
    done

    rm -rf "$D"

    echo "=== ORIGINAL NETWORK ==="
    ip -br addr show usb0
    ip route get 1.1.1.1
    systemctl is-active usb-dhcp.service

    echo "=== CLEANUP FINISHED: STATUS $RC ==="
    exit "$RC"
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

echo "=== CREATING NETWORK NAMESPACES ==="

ip netns add "$A"
ip netns add "$B"

for NS in "$A" "$B"; do
    ip -n "$NS" link set lo up
    ip netns exec "$NS" sysctl -w net.ipv4.ip_forward=1
done

ip link add uqwan0 type veth peer name uqwan1
ip link set uqwan1 netns "$B"

ip addr add 10.204.77.1/30 dev uqwan0
ip link set uqwan0 up

ip -n "$B" addr add 10.204.77.2/30 dev uqwan1
ip -n "$B" link set uqwan1 up
ip -n "$B" route add default via 10.204.77.1

echo "=== FIREWALL AND NAT ==="

nft -f - <<NFT
insert rule inet unoq_router forward iifname "usb0" counter drop comment "$TAG"
insert rule inet unoq_router forward iifname "uqbr0" counter drop comment "$TAG"
insert rule inet unoq_router forward iifname "uqbr0" oifname "uqbr0" counter accept comment "$TAG"
insert rule inet unoq_router forward iifname "uqwan0" oifname "wlan0" ip saddr 10.204.77.2 counter accept comment "$TAG"
insert rule inet unoq_router forward iifname "wlan0" oifname "uqwan0" ip daddr 10.204.77.2 ct state established,related counter accept comment "$TAG"

table ip unoq_demo_nat {
    chain postrouting {
        type nat hook postrouting priority srcnat;
        oifname "wlan0" ip saddr 10.204.77.2 counter masquerade
    }
}
NFT

NFT_ADDED=1

ip netns exec "$B" nft -f - <<'NFT'
table ip operator_nat {
    chain postrouting {
        type nat hook postrouting priority srcnat;
        oifname "uqwan1" ip saddr {
            10.77.0.0/24, 10.203.0.1
        } counter masquerade
    }
}
NFT

echo "=== STARTING MODEM TRANSPORT ==="

MODEMD_ARGS=()

if [[ -n "$SEQ" ]]; then
    MODEMD_ARGS+=("$SEQ")
fi

"${UNOQ_MODEMD:-$W/unoq-modemd}" "${MODEMD_ARGS[@]}" > "$D/modemd.log" 2>&1 9>&- &
PD=$!

for i in $(seq 1 50); do
    test -e /dev/unoq-modem && break
    kill -0 "$PD"
    sleep 0.1
done

test -e /dev/unoq-modem

python3 -u "$REPO/linux/ppp_hardware_relay.py" \
    "$D" > "$D/relay.log" 2>&1 9>&- &
PR=$!

for i in $(seq 1 50); do
    test -s "$D/ports" && break
    kill -0 "$PR"
    sleep 0.1
done

read -r PORT_A PORT_B < "$D/ports"

ip netns exec "$B" \
    python3 -u "$REPO/linux/virtual_lte_modem.py" "$PORT_B" \
    > "$D/modem.log" 2>&1 9>&- &
PB=$!

sleep 0.5

ip netns exec "$A" pppd "$PORT_A" \
    115200 local noauth nocrtscts \
    noccp noipv6 novj noipdefault \
    ipcp-accept-local ipcp-accept-remote \
    nodefaultroute nodetach debug \
    ip-pre-up-script /bin/true \
    ip-up-script /bin/true \
    ip-down-script /bin/true \
    connect "$CONNECT" \
    > "$D/client.log" 2>&1 9>&- &
PA=$!

echo "=== WAITING FOR PPP ==="

for i in $(seq 1 60); do
    for pid in "$PA" "$PB" "$PR" "$PD"; do
        kill -0 "$pid"
    done

    if ip -n "$A" -4 addr show ppp0 2>/dev/null |
        grep -q 'inet 10.203.0.1' &&
       ip -n "$B" -4 addr show ppp0 2>/dev/null |
        grep -q 'inet 10.203.0.2'; then
        break
    fi

    sleep 1
done

ip -n "$A" -4 addr show ppp0 | grep 'inet 10.203.0.1'
ip -n "$B" -4 addr show ppp0 | grep 'inet 10.203.0.2'

ip -n "$A" route add default dev ppp0
ip -n "$B" route add 10.77.0.0/24 dev ppp0

# Apply shaping only to the two simulated PPP endpoints.
if [[ -n ${UNOQ_PPP_RATE_KBIT:-} ]]; then
    [[ $UNOQ_PPP_RATE_KBIT =~ ^[1-9][0-9]{0,5}$ ]] || fail "Invalid PPP shaping rate"
    for NS in "$A" "$B"; do
        ip netns exec "$NS" tc qdisc replace dev ppp0 root cake bandwidth "${UNOQ_PPP_RATE_KBIT}kbit"
    done
fi

echo "=== PPP CONNECTIVITY ==="

ip netns exec "$A" ping -c 2 -W 5 10.203.0.2

echo "=== INTERNET CONNECTIVITY THROUGH PPP ==="

if ip netns exec "$A" ping -c 2 -W 5 1.1.1.1; then
    echo "PPP INTERNET ICMP: PASS"
else
    echo "PPP INTERNET ICMP: NOT CONFIRMED"
fi

echo "=== CREATING USB ETHERNET BRIDGE ==="

systemctl stop usb-dhcp.service
DHCP_STOPPED=1

ip link add uqbr0 type bridge stp_state 0
BRIDGE_CREATED=1

ip link set uqbr0 address 02:77:00:00:00:11

ip link add uqcli0 type veth peer name uqcli1
ip link set uqcli1 netns "$A"

ip -n "$A" link set uqcli1 name usb0
ip -n "$A" link set usb0 address 02:77:00:00:00:13

ip addr del 10.77.0.1/24 dev usb0

ip link set usb0 master uqbr0
ip link set uqcli0 master uqbr0

ip link set usb0 up
ip link set uqcli0 up
ip link set uqbr0 up

ip -n "$A" addr add 10.77.0.1/24 dev usb0
ip -n "$A" link set usb0 up

echo "=== BRIDGE PORTS ==="
bridge link

ip netns exec "$A" nft -f - <<'NFT'
table inet ipad_router {
    chain forward {
        type filter hook forward priority filter;
        policy drop;

        iifname "usb0" oifname "ppp0" counter accept
        iifname "ppp0" oifname "usb0" ct state established,related counter accept
    }
}
NFT

echo "=== STARTING ISOLATED DHCP SERVER ==="

ip netns exec "$A" dnsmasq \
    --keep-in-foreground \
    --log-facility=- \
    --conf-file=/etc/usb-dhcp.conf \
    --pid-file="$D/dnsmasq.pid" \
    --dhcp-leasefile="$D/dnsmasq.leases" \
    > "$D/dhcp.log" 2>&1 9>&- &
PH=$!

sleep 1
for pid in "$PH" "$PA" "$PB" "$PR" "$PD"; do
    kill -0 "$pid"
done

echo "=== USB LOGICAL REENUMERATION ==="

echo disconnect > /sys/class/udc/4e00000.usb/soft_connect
sleep 3
echo connect > /sys/class/udc/4e00000.usb/soft_connect

for TRY in $(seq 1 15); do
    if [[ "$(cat /sys/class/udc/4e00000.usb/state)" == configured ]] &&
       [[ "$(cat /sys/class/net/usb0/carrier)" == 1 ]]; then
        break
    fi
    sleep 1
done

test "$(cat /sys/class/net/usb0/carrier)" = 1

echo "=== IPAD ROUTING ==="
ip -n "$A" route
ip -n "$A" route get 1.1.1.1 from 10.77.0.8 iif usb0

echo "=== HOST ROUTING ==="
ip route get 1.1.1.1

echo "=========================================="
echo " VIRTUAL LTE GATEWAY: READY"
echo " TEST SAFARI ON THE IPAD NOW"
echo " STOP COMMAND: sudo kill -TERM $$"
echo "=========================================="

i=0
while true; do
    i=$((i + 1))
    for pid in "$PH" "$PA" "$PB" "$PR" "$PD"; do
        if ! kill -0 "$pid" 2>/dev/null; then
            echo "ERROR: Gateway process $pid terminated" >&2
            exit 1
        fi
    done

    echo "=== GATEWAY COUNTERS: SAMPLE $i ==="

    ip netns exec "$A" nft list table inet ipad_router

    ip -n "$A" neigh show dev usb0
    tail -5 "$D/dhcp.log"
    sleep 10
done

echo "=== TEST WINDOW COMPLETE ==="
