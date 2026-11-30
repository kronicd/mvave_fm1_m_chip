"""Look parts up in JLCPCB's assembly catalog (the same LCSC numbers), Basic parts first.

    python3 hardware/tools/jlc_lookup.py "100nF" 0603          # keyword, optional package filter
    python3 hardware/tools/jlc_lookup.py --code C41378174       # one part by LCSC number
    python3 hardware/tools/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5 10   # parts cost per board

Ranking: in stock and buyable first, then Basic, then Preferred Extended, then Extended, then the price at 10 pcs.
JLCPCB charges a feeder setup fee for each Extended part type in an assembly order (about $3); Basic parts have none.
"""
import json
import sys
import urllib.request

URL = "https://jlcpcb.com/api/overseas-pcb-order/v1/shoppingCart/smtGood/selectSmtComponentList"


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


def rank(item):
    ok = item["stockCount"] > 0 and item.get("isBuyComponent") == "1"
    return (not ok, {"basic": 0, "pref-ext": 1, "extended": 2}[lib(item)], price(item, 10) or 9e9)


def row(item):
    return {"lcsc": item["componentCode"], "model": item["componentModelEn"], "brand": item["componentBrandEn"],
            "package": item["componentSpecificationEn"], "lib": lib(item), "stock": item["stockCount"],
            "buyable": item.get("isBuyComponent") == "1", "p1": price(item, 1), "p10": price(item, 10),
            "describe": (item.get("describe") or "")[:110]}


def lookup(keyword, package=None, n=5):
    items = search(keyword)
    if package:
        items = [i for i in items if package.lower() in (i["componentSpecificationEn"] or "").lower()]
    return [row(i) for i in sorted(items, key=rank)[:n]]


def by_code(code):
    hits = [i for i in search(code, pages=1) if i["componentCode"] == code]
    return hits[0] if hits else None


def cost(bom_path, runs):
    import csv
    lines = list(csv.DictReader(open(bom_path)))
    items = {l["LCSC"]: by_code(l["LCSC"]) for l in lines if l["LCSC"]}
    print(f'{"LCSC":>10} {"lib":9} {"qty":>3} {"stock":>8}  {"each@1":>7}  part')
    for l in lines:
        i = items.get(l["LCSC"])
        if not i:
            print(f'{l["LCSC"] or "-":>10} {"?":9} {l["Qty"]:>3} {"":>8}  {"":>7}  {l["Comment"]}  NO PART')
            continue
        print(f'{l["LCSC"]:>10} {lib(i):9} {l["Qty"]:>3} {i["stockCount"]:>8}  ${price(i, 1):>6.4f}  {l["Comment"]}')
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


if __name__ == "__main__":
    if sys.argv[1] == "--cost":
        cost(sys.argv[2], [int(a) for a in sys.argv[3:]] or [5])
        sys.exit()
    if sys.argv[1] == "--code":
        res = [row(i) for i in search(sys.argv[2], pages=1) if i["componentCode"] == sys.argv[2]]
    else:
        res = lookup(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)
    for r in res:
        print(f'{r["lcsc"]:>10} {r["lib"]:9} {r["stock"]:>8} ${r["p1"]}/{r["p10"]} {r["model"]} [{r["package"]}] {r["brand"]}'
              f'{"" if r["buyable"] else " NOT BUYABLE"}\n{"":12}{r["describe"]}')
