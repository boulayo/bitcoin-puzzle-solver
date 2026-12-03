#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Leonardo Boulay
# One node of the network of puzzle 140, on the main chain, for three minutes: does the real table of BitTorrent answer, does it take the
# announce of this node, and which addresses are announced there under the key of the network (docs/NETWORK.md 7.9)? A node alone
# looks every two minutes, so two machines that start it within a minute of each other each find the other's address at the second
# look, even when neither can be dialled. It prints what it saw, and fails only when the table gave no answer at all.
# Usage: tests/peer/meet_mainnet.sh [PZPEER [SECONDS [PORT]]]    (default build/pzpeer, 180, 28140; in a folder it may write in.
# PZ_MEET_NET: other options than --puzzle 140, for a network of one's own)
set -u
P=${1:-build/pzpeer}
PORT=${3:-28140}
DIR=$(mktemp -d ./pzmeet.XXXXXX)
trap 'rm -rf "$DIR"' EXIT
# shellcheck disable=SC2086
"$P" node ${PZ_MEET_NET:---puzzle 140} --dir "$DIR/node" --listen "$PORT" --no-portmap --verbose > "$DIR/log" 2>&1 &
sleep "${2:-180}"
kill -INT $! 2>/dev/null
wait $! 2>/dev/null
grep -E "node |rendezvous: |bootstrap: |contacts|cannot" "$DIR/log"
answers=$(grep -c "rendezvous: [0-9]* addresses" "$DIR/log")
silent=$(grep -c "rendezvous: .*did not answer" "$DIR/log")
taken=$(sed -n 's/.*announced to \([0-9]*\) nodes.*/\1/p' "$DIR/log" | sort -n | tail -1)
found=$(sed -n 's/.*rendezvous: found \([^ ]*\).*/\1/p' "$DIR/log" | sort -u)
echo "the table of BitTorrent answered $answers of $((answers + silent)) looks; ${taken:-0} of its nodes took the announce of port $PORT"
echo "addresses under the key of the network (this node's own is one, from its second look on):" $found
[ "$answers" -gt 0 ] || { echo "MEET MAINNET FAILED: the table of BitTorrent gave no answer"; exit 1; }
echo "MEET MAINNET PASSED"
