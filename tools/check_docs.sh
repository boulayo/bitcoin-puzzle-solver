#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Leonardo Boulay
# The links of the documents: every relative link of every .md file must point to a file that exists. Each broken one is printed; the
# exit status is 1 when there is any. POSIX sh and grep only.
# Usage: tools/check_docs.sh      (from anywhere: it works in the repository root)
cd "$(dirname "$0")/.." || exit 2
bad=0
fail() { echo "  FAIL $*"; bad=$((bad + 1)); }

# every relative link ("[text](path)" and "![alt](path)", not http(s):, mailto: or #fragment) of every .md file resolves from the file's folder
# (not the vendored libraries: their README links to the parts of the upstream repository that were not copied)
n=$bad; nl=0
for f in $(find . -name '*.md' -not -path './build/*' -not -path './build_*' -not -path './dist-release/*' -not -path './.git/*' \
           -not -path './lib/secp256k1/*' | sort); do
    for link in $(grep -o '\]([^)]*)' "$f" | sed 's/^](//; s/)$//; s/ .*//' | grep -v -E '^(https?:|mailto:|#)' | sed 's/#.*//' | grep -v '^$' | sort -u); do
        nl=$((nl + 1))
        case $link in /*) target=$link ;; *) target=$(dirname "$f")/$link ;; esac
        [ -e "$target" ] || fail "$f links to $link, which does not exist"
    done
done
[ $n = $bad ] && echo "  OK   every relative link of the .md files resolves ($nl links)"

[ $bad = 0 ] && echo "check_docs: OK" || echo "check_docs: $bad broken links"
exit $((bad > 0))
