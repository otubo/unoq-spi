#!/bin/bash
set -euo pipefail

HOME_USER="$1"
SEQ="$2"
REPO="$HOME_USER/unoq-spi"
W="$HOME_USER/unoq-builds/uart-stream-experiment"

A="unoq-lte-client-$$"
B="unoq-lte-network-$$"
TAG="unoq-lte-demo-$$"

test -c /dev/ppp
test ! -e /dev/unoq-modem
test ! -L /dev/unoq-modem
test "$(cat /sys/class/net/usb0/carrier)" = 1
test "$(cat /proc/sys/net/ipv4/ip_forward)" = 1

ip -4 addr show usb0 | grep -qw '10.77.0.1/24'
ip route get 1.1.1.1 | grep -qw wlan0
systemctl is-active --quiet usb-dhcp.service

! ip link show uqwan0 >/dev/null 2>&1
! ip link show uqwan1 >/dev/null 2>&1
! nft list table ip unoq_demo_nat >/dev/null 2>&1

for DEV in uqbr0 uqcli0 uqcli1; do
    if ip link show "$DEV" >/dev/null 2>&1; then
        echo "Interface already exists: $DEV"
        exit 1
    fi
done

modprobe bridge

D=$(mktemp -d)

cleanup() {
    RC=$?
    trap - EXIT
    set +e

    echo "=== FINAL COUNTERS ==="

    ip -n "$A" -s link show ppp0
    ip -n "$B" -s link show ppp0
    ip netns exec "$A" nft list ruleset
    ip netns exec "$B" nft list ruleset

    nft list table ip unoq_demo_nat

    echo "=== CLEANUP ==="

    for PID in ${PH:-} ${PA:-} ${PB:-} ${PR:-} ${PD:-}; do
        kill -TERM "$PID" 2>/dev/null
    done

    for PID in ${PH:-} ${PA:-} ${PB:-} ${PR:-} ${PD:-}; do
        wait "$PID" 2>/dev/null
    done

    echo "=== RESTORING USB BRIDGE ==="

    if [[ ${BRIDGE_CREATED:-0} == 1 ]]; then
        ip link set usb0 nomaster 2>/dev/null
        ip link del uqcli0 2>/dev/null
        ip link del uqbr0 2>/dev/null
    fi

    if [[ ${DHCP_STOPPED:-0} == 1 ]]; then
        ip addr replace 10.77.0.1/24 dev usb0
        ip link set usb0 up

        systemctl start usb-dhcp.service || RC=1

        echo disconnect > /sys/class/udc/4e00000.usb/soft_connect
        sleep 2
        echo connect > /sys/class/udc/4e00000.usb/soft_connect
    fi

    ip netns del "$A" 2>/dev/null

    if [[ ${NFT_ADDED:-0} == 1 ]]; then
        for H in $(nft -a list chain inet unoq_router forward |
            awk -v tag="$TAG" \
                'index($0, "comment \"" tag "\"") {print $NF}'); do
            nft delete rule inet unoq_router forward handle "$H"
        done

        nft delete table ip unoq_demo_nat
    fi

    ip link del uqwan0 2>/dev/null
    ip netns del "$B" 2>/dev/null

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

"${UNOQ_MODEMD:-$W/unoq-modemd}" "$SEQ" > "$D/modemd.log" 2>&1 &
PD=$!

for i in $(seq 1 50); do
    test -e /dev/unoq-modem && break
    kill -0 "$PD"
    sleep 0.1
done

test -e /dev/unoq-modem

python3 -u "$REPO/linux/ppp_hardware_relay.py" \
    "$D" > "$D/relay.log" 2>&1 &
PR=$!

for i in $(seq 1 50); do
    test -s "$D/ports" && break
    kill -0 "$PR"
    sleep 0.1
done

read -r PORT_A PORT_B < "$D/ports"

ip netns exec "$B" \
    python3 -u "$REPO/linux/virtual_lte_modem.py" "$PORT_B" \
    > "$D/modem.log" 2>&1 &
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
    connect "/usr/sbin/chat -v -s -f $REPO/linux/unoq-modem.chat" \
    > "$D/client.log" 2>&1 &
PA=$!

echo "=== WAITING FOR PPP ==="

for i in $(seq 1 60); do
    kill -0 "$PA" "$PB" "$PR" "$PD"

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
    > "$D/dhcp.log" 2>&1 &
PH=$!

sleep 1
kill -0 "$PH" "$PA" "$PB" "$PR" "$PD"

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
