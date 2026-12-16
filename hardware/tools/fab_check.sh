#!/bin/sh
# Are a commit's fab files (hardware/<board>/fab/: the Gerber zip, bom.csv, cpl.csv) what fab.sh makes from that commit's
# board? Checks out the commit in a scratch worktree (the jlcpcb_tool submodule cloned from the local copy, .toolchain/ and
# the LCSC cache linked from this checkout: no network), runs fab.sh there (so every check it makes: the schematic current,
# ERC, the net check, DRC, board_checks.py, the Gerber hole check), and compares the result with the committed files,
# ignoring the dates KiCad writes into them. Exit 1 if anything fails or differs.
#   hardware/tools/fab_check.sh [commit] [board]        (default HEAD, hardware/sd-mic-board)
# The pre-push hook (.githooks/pre-push) runs it for each commit pushed that touches hardware/.
set -e
ROOT=$(git rev-parse --show-toplevel)
REV=$(git rev-parse "${1:-HEAD}")
BOARD=${2:-hardware/sd-mic-board}
NAME=$(basename "$BOARD")
WT=$(mktemp -d)/wt
cleanup() { git -C "$ROOT" worktree remove --force "$WT" >/dev/null 2>&1 || rm -rf "$WT"; git -C "$ROOT" worktree prune; }
trap cleanup EXIT
git -C "$ROOT" worktree add -q --detach "$WT" "$REV"
SUB=hardware/tools/jlcpcb_tool
SUBREV=$(git -C "$ROOT" rev-parse "$REV:$SUB")
rmdir "$WT/$SUB" 2>/dev/null || true
git clone -q --no-checkout "$ROOT/.git/modules/$SUB" "$WT/$SUB"
git -C "$WT/$SUB" checkout -q "$SUBREV" || { echo "fab_check: jlcpcb_tool $SUBREV isn't in the local submodule (git submodule update)"; exit 1; }
rm -rf "$WT/.toolchain"                    # (the checkout has .toolchain/fetch.sh: replaced by this one's, built)
ln -s "$ROOT/.toolchain" "$WT/.toolchain"
if [ -d "$ROOT/$BOARD/lcsc" ]; then rm -rf "$WT/$BOARD/lcsc"; ln -s "$ROOT/$BOARD/lcsc" "$WT/$BOARD/lcsc"; fi
mkdir -p "$WT/committed"
for f in bom.csv cpl.csv "$NAME-gerbers.zip"; do cp "$WT/$BOARD/fab/$f" "$WT/committed/" 2>/dev/null || true; done
echo "fab_check: $(git -C "$ROOT" log -1 --format='%h %s' "$REV" | cut -c1-90)"
if ! (cd "$WT" && FORCE=0 sh hardware/tools/fab.sh "$BOARD") > "$WT/fab.log" 2>&1; then
    grep 'fab:\|FAIL\|ERROR' "$WT/fab.log" | tail -8
    echo "fab_check: fab.sh fails on this commit"
    exit 1
fi
# the dates and the tool's own run stamps out, then compare
strip() { grep -v '"Version"\|CreationDate\|^; DRILL file\|"CreationDate"\|TF.GenerationSoftware\|^G04 Created by' "$1" || true; }
diffs=0
for f in bom.csv cpl.csv; do
    cmp -s "$WT/committed/$f" "$WT/$BOARD/fab/$f" || { echo "fab_check: fab/$f differs"; diffs=1; }
done
mkdir -p "$WT/a" "$WT/b"
unzip -q -o "$WT/committed/$NAME-gerbers.zip" -d "$WT/a" 2>/dev/null || { echo "fab_check: no committed Gerber zip"; diffs=1; }
unzip -q -o "$WT/$BOARD/fab/$NAME-gerbers.zip" -d "$WT/b"
for f in $(cd "$WT/b" && ls); do
    if [ ! -f "$WT/a/$f" ]; then echo "fab_check: $f missing from the committed zip"; diffs=1; continue; fi
    [ "$(strip "$WT/a/$f" | shasum)" = "$(strip "$WT/b/$f" | shasum)" ] || { echo "fab_check: $f differs"; diffs=1; }
done
for f in $(cd "$WT/a" && ls); do [ -f "$WT/b/$f" ] || { echo "fab_check: $f in the committed zip but not made"; diffs=1; }; done
if [ $diffs != 0 ]; then
    echo "fab_check: the committed fab files are stale: run hardware/tools/fab.sh $BOARD and commit fab/"
    exit 1
fi
echo "fab_check: fab files current"
