"""Look parts up in JLCPCB's assembly catalog (the same LCSC numbers), Basic parts first.

    python3 hardware/tools/jlc_lookup.py "100nF" 0603          # keyword, optional package filter
    python3 hardware/tools/jlc_lookup.py --code C41378174       # one part by LCSC number
    python3 hardware/tools/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5 10   # parts cost per board

An LCSC number (--code, --cost, or a keyword like C3659325) is looked up on JLCPCB's part-detail endpoint, the one its
part pages use: the search endpoint leaves out parts in some catalog states (the SGP41 on 2026-12-12: in stock and
orderable, status "temporaryNo", and search returned nothing for it). Keyword searches still go through search, so a
part can be missing from those; look it up by its number to be sure.

Ranking: in stock and buyable first, then Basic, then Preferred Extended, then Extended, then the price at 10 pcs.
JLCPCB charges a feeder setup fee for each Extended part type in an assembly order (about $3); Basic parts have none.

PCBA type: "econ" parts go on Economic or Standard assembly, "std-only" parts on Standard assembly only (0201 and
smaller, BGAs, some LGAs such as the ICS-43434: a part page's "PCBA Type: Standard Only"). From the catalog's
componentProductType: 0 and 2 checked against part pages (2026-12-12); anything else shows as "pcba?". --cost names
the parts that keep a board off Economic assembly, and any part short of stock for the run.
"""
import json
import sys
import urllib.request

URL = "https://jlcpcb.com/api/overseas-pcb-order/v1/shoppingCart/smtGood/selectSmtComponentList"
DETAIL_URL = "https://cart.jlcpcb.com/shoppingCart/smtGood/getComponentDetail?componentCode="
UA = {"User-Agent": "Mozilla/5.0", "Accept": "application/json"}


def search(keyword, pages=2, size=50):
    out = []
    for page in range(1, pages + 1):
        body = json.dumps({"keyword": keyword, "currentPage": page, "pageSize": size}).encode()
        req = urllib.request.Request(URL, body, {"Content-Type": "application/json", "User-Agent": "Mozilla/5.0"})
        data = json.load(urllib.request.urlopen(req, timeout=30))["data"]["componentPageInfo"]
        out += data["list"] or []
        if page * size >= data["total"]:
            break
    return out


def detail(code):
    """one part by its LCSC number, from the part-detail endpoint, in the search results' shape; None if unknown"""
    req = urllib.request.Request(DETAIL_URL + code, headers=UA)
    try:
        d = json.load(urllib.request.urlopen(req, timeout=30))
    except Exception:
        return None
    item = d.get("data") if d.get("code") == 200 else None
    if not item or item.get("componentCode") != code:
        return None
    item = dict(item)
    item.setdefault("componentPrices", item.get("prices") or [])
    if not item["componentPrices"]:
        item["componentPrices"] = item.get("prices") or []
    item["isBuyComponent"] = str(item.get("isBuyComponent"))
    item["stockCount"] = item.get("stockCount") or 0
    return item


def is_code(s):
    return len(s) > 1 and s[0] in "Cc" and s[1:].isdigit()


def price(item, qty):
    best = None
    for p in item.get("componentPrices") or []:
        if p["startNumber"] <= qty:
            best = p["productPrice"]
    return best


def lib(item):
    if item["componentLibraryType"] == "base":
        return "basic"
    return "pref-ext" if item.get("preferredComponentFlag") else "extended"


def pcba(item):
    """the assembly service that can place it: componentProductType 0 = Economic and Standard, 2 = Standard only"""
    return {0: "econ", 2: "std-only"}.get(item.get("componentProductType"), "pcba?")


def rank(item):
    ok = item["stockCount"] > 0 and item.get("isBuyComponent") == "1"
    return (not ok, {"basic": 0, "pref-ext": 1, "extended": 2}[lib(item)], price(item, 10) or 9e9)


def row(item):
    status = item.get("componentStatus")
    return {"lcsc": item["componentCode"], "model": item["componentModelEn"], "brand": item["componentBrandEn"],
            "package": item["componentSpecificationEn"], "lib": lib(item), "pcba": pcba(item), "stock": item["stockCount"],
            "buyable": item.get("isBuyComponent") == "1", "p1": price(item, 1), "p10": price(item, 10),
            "describe": (item.get("describe") or "")[:110],
            "status": status if status and status not in ("normal", "yes") else ""}


def lookup(keyword, package=None, n=5):
    if is_code(keyword):
        hit = by_code(keyword.upper())
        return [row(hit)] if hit else []
    items = search(keyword)
    if package:
        items = [i for i in items if package.lower() in (i["componentSpecificationEn"] or "").lower()]
    return [row(i) for i in sorted(items, key=rank)[:n]]


def by_code(code):
    """the detail endpoint first (it has every part); search for the preferred-extended flag it may lack"""
    item = detail(code)
    hits = [i for i in search(code, pages=1) if i["componentCode"] == code]
    if item is None:
        return hits[0] if hits else None
    if hits and "preferredComponentFlag" not in item:
        item["preferredComponentFlag"] = hits[0].get("preferredComponentFlag")
    return item


def cost(bom_path, runs):
    import csv
    lines = list(csv.DictReader(open(bom_path)))
    items = {l["LCSC"]: by_code(l["LCSC"]) for l in lines if l["LCSC"]}
    print(f'{"LCSC":>10} {"lib":9} {"pcba":8} {"qty":>3} {"stock":>8}  {"each@1":>7}  part')
    for l in lines:
        i = items.get(l["LCSC"])
        if not i:
            print(f'{l["LCSC"] or "-":>10} {"?":9} {"":8} {l["Qty"]:>3} {"":>8}  {"":>7}  {l["Comment"]}  NO PART')
            continue
        st = row(i)["status"]
        print(f'{l["LCSC"]:>10} {lib(i):9} {pcba(i):8} {l["Qty"]:>3} {i["stockCount"]:>8}  ${price(i, 1) or 0:>6.4f}  {l["Comment"]}'
              f'{"  (catalog status: " + st + ")" if st else ""}{"" if i.get("isBuyComponent") == "1" else "  NOT BUYABLE"}')
    for boards in runs:
        total, ext = 0.0, set()
        for l in lines:
            i = items.get(l["LCSC"])
            if not i:
                continue
            n = int(l["Qty"]) * boards
            total += (price(i, n) or 0) * n
            if lib(i) == "extended":
                ext.add(l["LCSC"])
        print(f"{boards} boards: parts ${total:.2f} (${total / boards:.2f} per board), "
              f"{len(ext)} Extended part types (JLCPCB adds a feeder fee per type, about $3 each)")
        short = [f'{l["Designator"]} {l["LCSC"]} ({items[l["LCSC"]]["stockCount"]} for {int(l["Qty"]) * boards})'
                 for l in lines if items.get(l["LCSC"]) and items[l["LCSC"]]["stockCount"] < int(l["Qty"]) * boards]
        if short:
            print(f"  SHORT of stock for {boards}: " + ", ".join(short) + " (JLCPCB also orders a few extras)")
    std = [f'{l["Designator"]} {l["LCSC"]}' for l in lines if items.get(l["LCSC"]) and pcba(items[l["LCSC"]]) != "econ"]
    print("PCBA type: " + ("every part can go on Economic assembly" if not std else
                           "Standard assembly needed for: " + ", ".join(std)))


if __name__ == "__main__":
    if sys.argv[1] == "--cost":
        cost(sys.argv[2], [int(a) for a in sys.argv[3:]] or [5])
        sys.exit()
    if sys.argv[1] == "--code":
        hit = by_code(sys.argv[2].upper())
        res = [row(hit)] if hit else []
    else:
        res = lookup(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)
    for r in res:
        print(f'{r["lcsc"]:>10} {r["lib"]:9} {r["pcba"]:8} {r["stock"]:>8} ${r["p1"]}/{r["p10"]} {r["model"]} [{r["package"]}] {r["brand"]}'
              f'{"" if r["buyable"] else " NOT BUYABLE"}{" (catalog status: " + r["status"] + ")" if r["status"] else ""}'
              f'\n{"":12}{r["describe"]}')
