#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Leonardo Boulay
# The shared linear search on one machine (docs/NETWORK.md 11): a custodian node and two homes (pzpeer run on a network with an address,
# each with its pzsolve) over two blocks of 2^34 keys, the key of the test in block 1. Home a starts on block 0 and home b on block 1 (the
# file "block" of a home is the block it resumes). It passes when home b finds the key, in FOUND.txt, and home a ends block 0: claimed,
# with its claim held by the node and sent once pzsolve scans block 1, picked meanwhile; or, about one time in ten at this size, with
# fewer proof keys than a claim needs (then not claimed, and said so). The key is among the first keys of block 1, and pzsolve scans each
# block from its start (--chunk-bits 34: one piece of its visit order), so home b finds it within seconds and the test lasts what the
# scan of block 0 does: 2^34 keys on every core, a few minutes (each home has 20 at most). These networks have no prize coin: no chain.
# With PZ_REGTEST, then the prize: a home alone on a network whose prize= coin is at its address, on that bitcoind (--rpc), which
# looks at the coin every 10 seconds on regtest. The test spends the coin, and the home stops its pzsolve and stays on as a node.
# Usage: [PZ_REGTEST=host:port:user:password] tests/peer/e2e_linear.sh    (pzsolve and pzpeer built)
set -u
BIN=$(pwd)/build
DIR=$(mktemp -d /tmp/pzlin.XXXXXX)
stop() { kill $(jobs -p) 2>/dev/null; wait 2>/dev/null; }
trap 'stop; rm -rf "$DIR"' EXIT
PORT=${PZ_E2E_PORT:-31000}
START=$((1 << 40))
K=$(python3 -c "import random; print(hex($START + (1 << 34) + random.SystemRandom().randrange(1 << 20, 1 << 24)))")   # early in block 1
CORES=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
flat() { tr -s '\r\n ' '   ' < "$1"; }                          # a log in one line: pzpeer wraps its lines at 80 columns
b58() {   # b58 VERSION HEX: the base58check text of the bytes, after a version byte (0x6f: an address of regtest; 0xef: a key)
    python3 -c "
import hashlib,sys
p=bytes([int(sys.argv[1],16)])+bytes.fromhex(sys.argv[2]); p+=hashlib.sha256(hashlib.sha256(p).digest()).digest()[:4]
n=int.from_bytes(p,'big'); a='123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz'; s=''
while n: n,r=divmod(n,58); s=a[r]+s
print('1'*(len(p)-len(p.lstrip(b'\0')))+s)" "$1" "$2"
}
ADDR=$(b58 6f "$(python3 tools/ref.py "$K" | awk '$1=="h160"{print $2}')")
printf 'net=lin%d\npuzzle=0\naddress=%s\nrange=%x:%x\nblockbits=34\nchain=regtest\nentry=127.0.0.1:%d\n' "$$" "$ADDR" $START \
    $((START + 2 * (1 << 34) - 1)) $PORT > "$DIR/net.txt"
"$BIN/pzpeer" node --network "$DIR/net.txt" --dir "$DIR/n" --listen $PORT --no-portmap > "$DIR/n.log" 2>&1 &
sleep 2
port=$PORT
block=0
for h in a b; do
    port=$((port + 1))
    mkdir -m 700 "$DIR/$h" && echo $block > "$DIR/$h/block"
    timeout 1200 "$BIN/pzpeer" run --network "$DIR/net.txt" --dir "$DIR/$h" --listen $port --no-portmap \
        --pzsolve "$BIN/pzsolve" --debug "$DIR/$h.debug" -- -t "$CORES" --no-gpu --chunk-bits 34 > "$DIR/$h.log" 2>&1 &
    block=$((block + 1))
    sleep 1
done
found= ended=
for t in $(seq 1 1200); do
    [ -f "$DIR/b/campaigns/b1/FOUND.txt" ] && found=1
    ended=$(grep -h "block 0 scanned" "$DIR/a.log" | head -1)
    [ -n "$found" ] && [ -n "$ended" ] && break
    sleep 1
done
sleep 3
stop
for h in a b; do echo "--- home $h"; sed 's/^/   /' "$DIR/$h.log" | grep -v "^   *$" | tail -8; done
held=$(( $(wc -c < "$DIR/n/claims.bin" 2>/dev/null || echo 40) > 40 ))
# the claim of block 0 is sent once pzsolve scans block 1, the block home a picked while it scanned block 0
first=$(flat "$DIR/a.log" | grep -o "block 1: pzsolve scans it\|block 0 scanned and claimed" | head -1)
case "$ended" in
*"and claimed"*) claimed=$held; [ "$first" = "block 1: pzsolve scans it" ] || claimed=0 ;;
*"not claimed"*) claimed=1; echo "   block 0 had too few near misses to be claimed (about one time in ten with blocks of 2^34 keys)" ;;
*) claimed=0 ;;
esac
if ! { [ -n "$found" ] && grep -qi "$(printf '%x' "$K" | sed 's/^0*//')" "$DIR/b/campaigns/b1/FOUND.txt" && [ "$claimed" = 1 ]; }; then
    echo "E2E LINEAR FAILED (key found: ${found:-no}; block 0: ${ended:-not ended}; claims at the node: $held; before the claim: ${first:-nothing}; files in $DIR)"
    trap - EXIT
    exit 1
fi
echo "   the key found by home b; $ended; the node holds the claims: $held"
[ -z "${PZ_REGTEST:-}" ] && { echo "E2E LINEAR PASSED (without PZ_REGTEST: the prize not tried)"; exit 0; }

# The prize: a coin of 1 BTC at the address of a key outside the range, named by the prize= line; the home looks at it at its start
IFS=: read -r RH RP RU RW <<< "$PZ_REGTEST"
rpc() {   # rpc [wallet] METHOD PARAMS_JSON: the result as JSON text
    local path=/ m=$1 p=$2
    [ "$m" = wallet ] && { path=/wallet/pz; m=$2; p=$3; }
    curl -s --user "$RU:$RW" --data-binary "{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"$m\",\"params\":$p}" "http://$RH:$RP$path" |
        python3 -c 'import json,sys; r=json.load(sys.stdin); print(json.dumps(r["result"]) if r["error"] is None else "ERROR " + json.dumps(r["error"]))'
}
rpc createwallet '["pz"]' >/dev/null; rpc loadwallet '["pz"]' >/dev/null   # made by an earlier run: loaded again after a restart of the node
MINE=$(rpc wallet getnewaddress '["", "legacy"]' | tr -d '"')
case $MINE in ERROR*|"") echo "E2E LINEAR FAILED: the node gives no address: $MINE"; exit 1;; esac
rpc generatetoaddress "[101, \"$MINE\"]" >/dev/null
P=$(python3 -c "import os; print(hex((1 << 50) + int.from_bytes(os.urandom(6), 'big')))")
PADDR=$(b58 6f "$(python3 tools/ref.py "$P" | awk '$1=="h160"{print $2}')")
PWIF=$(b58 ef "$(printf '%064x' "$P")01")
FUND=$(rpc wallet sendtoaddress "[\"$PADDR\", 1]" | tr -d '"')
FVOUT=$(rpc wallet gettransaction "[\"$FUND\"]" | python3 -c '
import json,sys; t=json.load(sys.stdin); print(next(d["vout"] for d in t["details"] if d["address"] == sys.argv[1] and d["category"] == "send"))' "$PADDR")
rpc generatetoaddress "[1, \"$MINE\"]" >/dev/null
printf 'net=lip%d\npuzzle=0\naddress=%s\nrange=%x:%x\nblockbits=34\nchain=regtest\nprize=%s:%s:100000000\n' "$$" "$PADDR" $START \
    $((START + 2 * (1 << 34) - 1)) "$FUND" "$FVOUT" > "$DIR/prize.txt"
mkdir -m 700 "$DIR/p"
"$BIN/pzpeer" run --network "$DIR/prize.txt" --dir "$DIR/p" --rpc "$PZ_REGTEST" --listen 0 --no-bt --no-portmap \
    --pzsolve "$BIN/pzsolve" --debug "$DIR/p.debug" -- -t 1 --no-gpu > "$DIR/p.log" 2>&1 &
HOME_P=$!
for t in $(seq 60); do flat "$DIR/p.log" | grep -q "pzsolve scans it" && break; sleep 1; done
# the coin spent in a block, as by whoever found the key: the home sees it within 10 seconds, stops pzsolve and stays on
RAW=$(rpc createrawtransaction "[[{\"txid\": \"$FUND\", \"vout\": $FVOUT}], {\"$MINE\": 0.999}]" | tr -d '"')
SIGNED=$(rpc signrawtransactionwithkey "[\"$RAW\", [\"$PWIF\"]]" | python3 -c 'import json,sys; print(json.load(sys.stdin)["hex"])' 2>/dev/null)
SPENT=$(rpc sendrawtransaction "[\"$SIGNED\"]" | tr -d '"')
rpc generatetoaddress "[1, \"$MINE\"]" >/dev/null
for t in $(seq 60); do flat "$DIR/p.log" | grep -q "the prize has been taken" && break; sleep 1; done
sleep 5
flat "$DIR/p.log" | grep -q "pzsolve scans it.*the prize has been taken: the search stops" && kill -0 $HOME_P 2>/dev/null &&
    ! pgrep -f "$DIR/p/campaigns" >/dev/null && stopped=1 || stopped=
stop
echo "--- the home of the prize"; sed 's/^/   /' "$DIR/p.log" | grep -v "^   *$" | tail -8
if [ -n "$stopped" ]; then
    echo "   the prize coin spent in transaction $SPENT: the home stopped pzsolve and ran on as a node"
    echo "E2E LINEAR PASSED"
    exit 0
fi
echo "E2E LINEAR FAILED: the home did not stop its search once the prize coin was spent (transaction: $SPENT; files in $DIR)"
trap - EXIT
exit 1
