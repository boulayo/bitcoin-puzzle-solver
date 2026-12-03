#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Leonardo Boulay
# The test of two computers on a puzzle that is solved already, on one machine: two homes in two folders run pzpeer on puzzle N of the
# main chain (default 48) with --allow-solved. They search its key from its public key, meet, prove their pieces of the key to each
# other, look up the coins of its address, find none worth a payout and pay nothing. Then each prints its piece (pzpeer piece), the
# two pieces give the key (pzpeer key), and the key is the one of the table (pzsolve puzzle N). Nothing is sent to the chain.
# The chain is read from the public Electrum servers of the program (the first start fetches the block headers, minutes; a copy of
# pzchain/headers.bin, which pzpeer netcheck --chain leaves, is taken when it is there), or, with PZ_RPC, from a bitcoind.
# One home has only tame walkers and the other only wild ones (PZ_TEST_HERD, which pzsolve reads), so that their walks meet each other
# before one of them finds the key alone. A home that does find it alone looks up the coins, sends nothing and shows the key, which is
# checked too, and a new try starts, up to 3.
# A puzzle this small is searched in seconds, and pzsolve finds its points faster than a home publishes them: the two meet early or
# late by chance. A puzzle the machines search for an hour is the test of two real computers (docs/NETWORK.md 10).
# Usage: [PZ_RPC=H:P:USER:PASSWORD] [PZ_BIN=FOLDER] [PZ_E2E_PORT=BASE] tests/peer/try_solved.sh [N]
#   PZ_BIN: where pzsolve, pzpeer and pzsign are (default build).
#   PZ_CHAIN=regtest: the same puzzle on that chain, from a network file made here, for a machine that cannot reach the main chain;
#   with PZ_RPC, or with PZ_ELECTRUM="HOST:PORT HOST:PORT" (tests/peer/electrum_bridge.py).
set -u
N=${1:-48}
BIN=${PZ_BIN:-build}; EXE=; [ -f "$BIN/pzpeer.exe" ] && EXE=.exe
PORT=$((${PZ_E2E_PORT:-30000} + 700))
fail() { echo "TRY SOLVED FAILED: $1"; exit 1; }
flat() { tr -s '\r\n ' '   ' < "$1"; }                        # a log in one line: pzpeer wraps its lines at 80 columns
nocr() { tr -d '\r' < "$1" > "$1.lf" && mv "$1.lf" "$1"; }    # the line ends of Windows
KEY=$("$BIN/pzsolve$EXE" puzzle "$N" 2>/dev/null | sed -n 's/.*solved, the key is 0x\([0-9a-f]*\).*/\1/p')
[ -n "$KEY" ] || fail "puzzle $N is not a solved puzzle of the table ($BIN/pzsolve$EXE puzzle $N)"
DIR=$(mktemp -d "${TMPDIR:-/tmp}/pzsolved.XXXXXX") || fail "no folder for the homes"
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$DIR"' EXIT
NET=(--puzzle "$N"); PAY=1BitcoinEaterAddressDontSendf59kuE
if [ -n "${PZ_CHAIN:-}" ]; then                               # the network of the puzzle on another chain
    PUB=$("$BIN/pzsolve$EXE" puzzle "$N" 2>/dev/null | grep -oE '0[23][0-9a-f]{64}' | head -1)
    DP=$(((N - 1) / 2 - 22)); [ $DP -ge 8 ] || DP=8          # the zero bits pzpeer gives the network of a solved puzzle
    printf 'net=p%d\npuzzle=%d\npubkey=%s\nrange=%x:%x\njumpseed=%064d\nschema=net-06\ndpbits=%d\nchain=%s\n' \
        "$N" "$N" "$PUB" $((1 << (N - 1))) $(((1 << N) - 1)) 0 $DP "$PZ_CHAIN" > "$DIR/net.txt"
    NET=(--network "$DIR/net.txt"); PAY=mipcBbFg9gMiCh81Kj8tqqdgoZub1ZJRfn
fi
CHAIN=()
[ -n "${PZ_RPC:-}" ] && CHAIN=(--rpc "$PZ_RPC")
for s in ${PZ_ELECTRUM:-}; do CHAIN+=(--electrum "$s"); done
export PZ_TEST_CHECKPOINT_INTERVAL=3                          # pzsolve writes its points every 3 seconds, not every 60

for try in 1 2 3; do
    T="$DIR/try$try"; i=0
    for h in a b; do
        mkdir -p "$T/$h" && chmod 700 "$T/$h"
        [ ${#CHAIN[@]} = 0 ] && [ -f pzchain/headers.bin ] && cp pzchain/headers.bin "$T/$h/headers.bin"
        [ $h = a ] && herd=tame || herd=wild
        # the two find each other at this address; --solo-wait: a home that finds the key alone stays half a minute for the other
        PZ_TEST_HERD=$herd "$BIN/pzpeer$EXE" run "${NET[@]}" --allow-solved --dir "$T/$h" --payout $PAY --accept-terms ${CHAIN[@]+"${CHAIN[@]}"} \
            --listen $((PORT + i)) --peer 127.0.0.1:$((PORT + 1 - i)) --allow-private --no-bt --no-portmap --exit-when-done --solo-wait 30 \
            --pzsolve "$BIN/pzsolve$EXE" --pzsign "$BIN/pzsign$EXE" --debug "$T/$h.debug" -- -t 1 --no-gpu > "$T/$h.log" 2>&1 &
        eval "PID_$h=$!"; i=1
    done
    # until both ended; once one did, the other has a minute left; half an hour in all (the first headers take minutes)
    left=1800
    while kill -0 "$PID_a" 2>/dev/null || kill -0 "$PID_b" 2>/dev/null; do
        sleep 1; left=$((left - 1))
        if ! kill -0 "$PID_a" 2>/dev/null || ! kill -0 "$PID_b" 2>/dev/null; then [ $left -gt 60 ] && left=60; fi
        [ $left -le 0 ] && { kill "$PID_a" "$PID_b" 2>/dev/null; break; }
    done
    wait
    for h in a b; do echo "== try $try, the terminal of home $h"; cat "$T/$h.log"; done
    for h in a b; do grep -q "pzsolve started" "$T/$h.log" || { trap - EXIT; fail "home $h did not start (logs in $T)"; }; done
    if flat "$T/a.log" | grep -q "nothing is paid" && flat "$T/b.log" | grep -q "nothing is paid"; then
        for h in a b; do
            "$BIN/pzpeer$EXE" piece "${NET[@]}" --dir "$T/$h" > "$T/$h.piece" || { cat "$T/$h.piece"; fail "pzpeer piece of home $h"; }
            nocr "$T/$h.piece"; echo "== pzpeer piece of home $h"; cat "$T/$h.piece"
        done
        echo "== pzpeer key, with the lines of both"
        grep -h '^pzpiece1:' "$T/a.piece" "$T/b.piece" | "$BIN/pzpeer$EXE" key > "$T/key" || { cat "$T/key"; fail "pzpeer key"; }
        nocr "$T/key"; cat "$T/key"
        grep -q "^private key hex: 0x$KEY\$" "$T/key" && grep -q "^puzzle: *$N\$" "$T/key" || fail "the key of the pieces is not 0x$KEY, of puzzle $N"
        # one piece alone, twice: no key
        grep -h '^pzpiece1:' "$T/a.piece" "$T/a.piece" | "$BIN/pzpeer$EXE" key > /dev/null 2>&1 && fail "pzpeer key made a key from the pieces of one home"
        echo "TRY SOLVED PASSED: puzzle $N, nothing to pay, the key 0x$KEY from the two pieces"
        exit 0
    fi
    for h in a b; do                                           # the chain did not answer: its reason, as the home gave it
        WHY=$(flat "$T/$h.log" | grep -o "the chain of this home is not ready: [^[]*" | head -1)
        [ -z "$WHY" ] || { trap - EXIT; fail "$WHY(home $h; logs in $T)"; }
    done
    SOLO=; for h in a b; do flat "$T/$h.log" | grep -q "found the key on its own" && SOLO=$h; done
    [ -n "$SOLO" ] || { trap - EXIT; fail "no session and no key (logs in $T)"; }
    flat "$T/$SOLO.log" | grep -q "nothing is sent" && flat "$T/$SOLO.log" | grep -q "THE KEY OF THE PUZZLE: 0x$KEY " ||
        { trap - EXIT; fail "home $SOLO found the key on its own, and did not end with nothing to send and the key 0x$KEY (logs in $T)"; }
    echo "   home $SOLO found the key 0x$KEY on its own before the two met, and sent nothing: a new try"
done
echo "TRY SOLVED PASSED without a session: in 3 tries a home found the key 0x$KEY of puzzle $N on its own first, and sent nothing"
