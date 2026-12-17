# Sourced by the sims: the few things that differ between GNU (Linux) and BSD (macOS) tools, detected once.
#   SED_FLAVOUR  gnu | bsd     sed --version only works on GNU sed
#   AWK_FLAVOUR  gawk | mawk | bsd
#   sedi EXPR FILE             sed in place: GNU takes -i, BSD needs -i '' (a suffix argument, even if empty)
#   calc EXPR                  arithmetic on decimals, through awk (bc isn't installed everywhere, and GNU bc rejects
#                              1e-5); EXPR is an awk expression, e.g. calc "$T + 1e-5"
# Things that need no branch and are used plainly: mktemp -d, awk -v (but never name a variable after an awk
# builtin: GNU awk refuses -v exp=..., since exp() is its function), printf.

if sed --version >/dev/null 2>&1; then SED_FLAVOUR=gnu; else SED_FLAVOUR=bsd; fi
case "$(awk --version 2>/dev/null | head -n 1)" in
    *"GNU Awk"*) AWK_FLAVOUR=gawk ;;
    *) if awk -W version 2>/dev/null | grep -qi mawk; then AWK_FLAVOUR=mawk; else AWK_FLAVOUR=bsd; fi ;;
esac

sedi() {
    if [ "$SED_FLAVOUR" = gnu ]; then sed -i "$1" "$2"; else sed -i '' "$1" "$2"; fi
}

calc() {
    awk "BEGIN { printf \"%.10g\n\", ($1) }"
}
