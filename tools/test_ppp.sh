#!/usr/bin/env bash
#
# Phase 2 validation: use Fedora as a PPP *client* against the ESP32 PPP
# *server*, mirroring the proven MiamiDX settings (115200 8N1, XON/XOFF,
# no auth, no IPv6, no VJ, no CCP).
#
# The ESP32 is the server at 10.77.0.1; this host is the peer at 10.77.0.2.
# pppd's "<local>:<remote>" is written from THIS host's point of view, so we
# pass 10.77.0.2:10.77.0.1.
#
# Safety: this does NOT touch your default route. It brings up ppp0 with
# `nodefaultroute` and only adds an explicit host route so you can ping the
# gateway and (optionally) one test target over PPP. `cleanup` on exit removes
# anything it added. Your normal internet connection is left intact.
#
# Usage:
#   sudo ./test_ppp.sh /dev/ttyUSB0
#   sudo ./test_ppp.sh /dev/ttyUSB0 1.1.1.1      # also route one target via PPP
#
set -euo pipefail

DEV="${1:-/dev/ttyUSB0}"
TEST_TARGET="${2:-}"
SERVER_IP="10.77.0.1"
LOCAL_IP="10.77.0.2"

if [[ $EUID -ne 0 ]]; then
  echo "Run with sudo (pppd needs root)." >&2
  exit 1
fi
if [[ ! -e "$DEV" ]]; then
  echo "Serial device $DEV not found. Is the ESP32 plugged in? Check: ls -l /dev/ttyUSB* /dev/ttyACM*" >&2
  exit 1
fi

PPPD_PID=""
ADDED_ROUTE=""

cleanup() {
  echo
  echo "--- cleanup ---"
  [[ -n "$ADDED_ROUTE" ]] && ip route del "$ADDED_ROUTE" 2>/dev/null && echo "removed route $ADDED_ROUTE" || true
  if [[ -n "$PPPD_PID" ]] && kill -0 "$PPPD_PID" 2>/dev/null; then
    kill "$PPPD_PID" 2>/dev/null || true
    sleep 1
  fi
  echo "done."
}
trap cleanup EXIT INT TERM

echo "=== Phase 2: Fedora PPP client -> ESP32 PPP server ==="
echo "device=$DEV  local=$LOCAL_IP  server=$SERVER_IP"
echo "Starting pppd (debug, foreground logging to /tmp/thea-ppp.log)..."

# Match the proven, working option set exactly.
pppd "$DEV" 115200 \
  "${LOCAL_IP}:${SERVER_IP}" \
  local noauth xonxoff \
  passive nodetach debug \
  nodefaultroute noipv6 novj noccp \
  > /tmp/thea-ppp.log 2>&1 &
PPPD_PID=$!

echo "pppd pid=$PPPD_PID. Waiting up to 30s for ppp0 to come up..."
for i in $(seq 1 30); do
  if ip -4 addr show ppp0 2>/dev/null | grep -q "$LOCAL_IP"; then
    break
  fi
  if ! kill -0 "$PPPD_PID" 2>/dev/null; then
    echo "pppd exited early. Log:" >&2
    tail -n 40 /tmp/thea-ppp.log >&2
    exit 1
  fi
  sleep 1
done

if ! ip -4 addr show ppp0 2>/dev/null | grep -q "$LOCAL_IP"; then
  echo "ppp0 did not reach $LOCAL_IP in time. Last log lines:" >&2
  tail -n 40 /tmp/thea-ppp.log >&2
  exit 1
fi

echo "--- ppp0 is up ---"
ip -4 addr show ppp0
echo
echo "--- ping gateway $SERVER_IP (local PPP link) ---"
ping -c 5 -I ppp0 "$SERVER_IP" || true

if [[ -n "$TEST_TARGET" ]]; then
  echo
  echo "--- routing $TEST_TARGET via PPP and pinging (NAPT through ESP32 Wi-Fi) ---"
  ip route add "$TEST_TARGET/32" dev ppp0
  ADDED_ROUTE="$TEST_TARGET/32"
  ping -c 5 "$TEST_TARGET" || true
fi

echo
echo "Negotiation log (grep LCP/IPCP):"
grep -E "LCP|IPCP|asyncmap|local IP|remote IP" /tmp/thea-ppp.log | tail -n 30 || true
echo
echo "Full log: /tmp/thea-ppp.log"
echo "Press Ctrl-C to tear down ppp0 and exit cleanly."
# Keep the link up for interactive testing until the operator interrupts.
wait "$PPPD_PID"
