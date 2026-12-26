"""Merge cached, public PS4 release pages into an existing schema 1 catalog."""
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import sys
from urllib.parse import parse_qs, quote

from lxml import html
from love_games_index import clean, field, title_key, version

SOURCES = {"ptg": "PlayToGames", "all": "ALL-TOR", "rutor": "Rutor",
           "rutracker": "RuTracker", "nnm": "NNM-Club", "pirate": "PirateGames", "coop": "Coop-Gamers"}
# Saved public detail pages only. Do not follow login, redirect or download links.
SAVED = {
    "rutor": ("//*[@id='index']//h1|//h1", "//*[@id='details']|//*[@id='index']"),
    "rutracker": ("//*[@id='topic-title']|//h1", "//*[contains(@class,'post_body')]"),
    "nnm": ("//a[contains(@class,'maintitle')]|//h1", "//*[contains(@class,'postbody')]"),
    "pirate": ("//h1", "//*[@id='dle-content']|//article"),
    "coop": ("//h1", "//article|//*[@id='dle-content']"),
}
COVER = re.compile(r"https://(?:playtogames\.net/wp-content/uploads/\d{4}/\d\d/|"
                   r"img\d+\.pixhost\.cc/images/\d+/)[\w%.-]+\.(?:png|jpe?g|webp)", re.I)


def document(path):
    if path.stat().st_size > 2097152:
        raise ValueError("page too large")
    data = path.read_bytes()
    try:
        data.decode("utf8")
        encoding = "utf-8"
    except UnicodeDecodeError:
        encoding = "windows-1251"
    return html.fromstring(data, parser=html.HTMLParser(encoding=encoding, no_network=True))


def hashes(links):
    for link in links:
        if not link.startswith("magnet:?") or len(link) > 4096:
            continue
        for xt in parse_qs(link[8:]).get("xt", []):
            if re.fullmatch("urn:btih:[0-9a-f]{40}", xt, re.I):
                yield xt[9:].lower()


def text(doc, path):
    return clean(" ".join(doc.xpath(path+"//text()")))


def extract(root, name):
    src, _, num = name.split("-")
    d = document(root / (name+".html"))
    files = desc = image = ""
    if src == "ptg":
        if not d.xpath("//main//article[contains(@class,'platform-ps4') and contains(concat(' ',@class,' '),' post-"+num+" ')]"):
            return
        title = text(d, "//h1[@class='ptg-single-title']")
        body = text(d, "//div[@class='ptg-meta-row']")
        files = text(d, "//section[h2='Содержимое раздачи']")
        if ".pkg" not in files.lower() or re.search(r"\b(?:PS4HEN|Hamachi)\b|конвертер игр", title, re.I):
            return
        desc = text(d, "//section[h2='Описание игры']/div[contains(@class,'ptg-block-content')]")
        size = text(d, "//section[contains(@class,'ptg-download-block')]")
        links = d.xpath("//code[@class='ptg-magnet-text']/text()")
        image = d.xpath("string(//main//article//img/@src)")
    elif src == "all":
        title = text(d, "//*[@id='dle-content']//h3[1]")
        body = text(d, "//div[contains(@class,'bg-light p-3')]")
        size = text(d, "//*[@id='dle-content']//*[contains(@class,'header')]")
        image = d.xpath("string(//div[contains(@class,'post-body')]//img/@src)")
        links = d.xpath("//div[contains(@class,'post-body')]//a[starts-with(@href,'magnet:?')]/@href")
        other = root / ("all-mag-"+num+".html")
        if other.exists() and "/cnt.php?post="+num in d.xpath("//a[contains(@class,'btn-magnet-link')]/@href"):
            links += document(other).xpath("//a[starts-with(@href,'magnet:?')]/@href")
    else:
        heading, selector = SAVED[src]
        title = clean(d.xpath("string(("+heading+")[1])"))
        nodes = d.xpath(selector)
        if not nodes:
            return
        body = size = text(nodes[0], ".")
        links = nodes[0].xpath(".//a[starts-with(@href,'magnet:?')]/@href|.//code/text()")
    btih = sorted(set(hashes(links)))
    if not btih or not re.search(r"\b(?:PS\s*4|PlayStation\s*4)\b", title, re.I) or re.search(r"\bPS5\b", title, re.I):
        return
    code = field(body, r"Код (?:диска|игры)\s*:\s*(CUSA[- ]?\d{5})").upper()
    if not code:
        codes = set(re.findall(r"CUSA[- ]?(\d{5})", title+" "+files, re.I))
        if len(codes) == 1:
            code = "CUSA"+codes.pop()
    code = re.sub("[- ]", "", code)
    if src in SAVED and (not code or len(btih) != 1):
        return
    ver = version(field(title, r"(?:\[v?\s*|\(v\s*)(\d{1,2}\.\d{1,2})[\])]") or
                  field(body, r"Версия (?:игры|приложения)\s*:\s*v?(\d{1,2}\.\d{1,2})\b"))
    fw = version(field(body, r"(?:Мин\.|Минимальная версия|Требуемая версия) прошивк[аи]\s*:\s*(\d{1,2}\.\d{1,2})\b"))
    region = (field(body, r"Регион(?: игры)?\s*:\s*(EUR|USA|JPN|ASIA|RUS|RF)\b")
              or field(title, r"\[(EUR|USA|JPN|ASIA|RUS|RF)\]")).upper()
    short = re.sub(r"^(?:\[[^]]+\]\s*)+", "", title)
    short = re.split(r"\[|\(CUSA|\(v\d+\.\d+\)|\s*(?:\(\d{4}\)\s*)?\bPS4\b", short, 1, flags=re.I)[0].strip(" -:|").rstrip("( ")
    if not short or len(short.encode()) > 600:
        return
    desc = desc or field(body, r"Описание\s*:\s*(.{12,550})")
    if len(desc) >= 450:
        desc = desc[:447].rsplit(" ", 1)[0]+"…"
    row = dict(title=short, title_id=code, version=ver, min_fw=fw, region=region, description=desc,
               cover=quote(image,safe=":/%") if COVER.fullmatch(image) else "")
    mode = field(body, r"(?:PlayStation|PS4?|Шлем)\s*VR\s*:\s*(Требуется|Поддерживается)\b").lower()
    if mode or re.search(r"\bVR (Only|Compatible)\b", title, re.I):
        row["vr"] = "required" if mode == "требуется" or re.search("VR Only", title, re.I) else "optional"
        row["category"] = "VR_GAME"
    elif re.search(r"\bPS4?\s*VR\b", title, re.I):
        row["category"] = "VR_GAME"
    amount = field(size, r"\b(\d+(?:[.,]\d+)?\s*(?:ГБ|МБ|GB|MB))\b")
    label = SOURCES[src]+" #"+num+("  "+amount if amount else "")
    return {k:v for k,v in row.items() if v}, [dict(btih=h, label=label) for h in btih]


def names(row):
    # Keep edition names intact. A year or a repeated number in brackets is
    # not an edition. Avoid matching unrelated collections by a short alias.
    title = re.sub(r"\s*\((?:19|20)\d\d\)$", "", row["title"])
    title = re.sub(r"\b([IVX]+)\s*\(\d{1,2}\)", r"\1", title)
    keys = {title_key(title)}
    if " / " in title:
        primary = title_key(title.split(" / ")[0])
        if len(primary)>=6:
            keys.add(primary)
    return keys - {""}


def merge(root, base, out):
    with base.open(encoding="utf-8") as f:
        header = json.loads(next(f))
        rows = [json.loads(line) for line in f]
    if header != {"schema": 1, "count": len(rows)}:
        raise ValueError("invalid input")
    start = len(rows)
    known = {m["btih"] for row in rows for m in row.get("magnets", [])}
    by_id, by_name = defaultdict(set), defaultdict(set)
    stats, changed = Counter(), set()

    def register(i):
        if rows[i].get("title_id"):
            by_id[rows[i]["title_id"]].add(i)
        for key in names(rows[i]):
            by_name[key].add(i)

    for i in range(start):
        register(i)
    for src in SOURCES:
        listing = root / (src+"-index.json")
        pages = json.loads(listing.read_text()) if listing.exists() else [p.stem for p in root.glob(src+"-card-*.html")]
        for name in sorted(pages):
            if not re.fullmatch(src+"-card-[0-9]{1,12}", name) or not (root/(name+".html")).exists():
                continue
            stats[src+"_read"] += 1
            try:
                entry = extract(root, name)
            except (ValueError, html.etree.ParserError):
                stats[src+"_invalid"] += 1
                continue
            if not entry:
                continue
            row, variants = entry
            variants = [m for m in variants if m["btih"] not in known]
            if not variants:
                continue
            code, ver = row.get("title_id"), row.get("version")
            same = set().union(*(by_name[k] for k in names(row)))
            same = [i for i in sorted(same) if not code or rows[i].get("title_id", code) == code]
            if code:
                exact = [i for i in same if i in by_id[code]]
                if exact:
                    same = exact
            matches = [i for i in same if rows[i].get("version") == ver and
                       (not row.get("region") or rows[i].get("region", row["region"]) == row["region"])]
            if len(matches) > 1:
                matches = [i for i in matches if rows[i].get("region") == row.get("region")
                           and title_key(rows[i]["title"]) == title_key(row["title"])]
            if len(matches) == 1 and (ver or code or rows[matches[0]]["title"] == row["title"]):
                idx = matches[0]
                for k in ("description", "cover", "vr", "category"):
                    if k in row:
                        rows[idx].setdefault(k, row[k])
            else:
                if code and len(same) == 1 and rows[same[0]].get("title_id") == code:
                    other = rows[same[0]]
                    if other.get("cover"):
                        row["cover"] = other["cover"]
                    for k in ("vr", "category"):
                        if k in other:
                            row.setdefault(k, other[k])
                idx = len(rows)
                rows.append(row)
                register(idx)
            if len(variants)+sum(len(rows[idx].get(k, [])) for k in ("choices", "magnets")) > 32:
                raise ValueError("too many variants")
            rows[idx].setdefault("magnets", []).extend(variants)
            known.update(m["btih"] for m in variants)
            stats[src+"_magnets"] += len(variants)
            if idx < start:
                changed.add(idx)
    keys = [tuple(r.get(k, "") for k in ("title_id", "version", "region", "title")) for r in rows]
    if len(set(keys)) != len(keys):
        raise ValueError([k for k,n in Counter(keys).items() if n > 1][:8])
    rows.sort(key=lambda r:r["title"].casefold())
    counts = [len(r.get("choices", []))+len(r.get("magnets", [])) for r in rows]
    lines = [json.dumps(r, ensure_ascii=False, separators=(",", ":")).encode()
             for r in [{"schema":1, "count":len(rows)}]+rows]
    data = b"\n".join(lines)+b"\n"
    if len(rows)>6000 or max(map(len,lines))>16384 or len(data)>6*1024*1024:
        raise ValueError("catalog exceeds application limits")
    out.write_bytes(data)
    print(dict(stats), "existing updated", len(changed), "new", len(rows)-start,
          "cards", len(rows), "multiple", sum(n>1 for n in counts), "variants", sum(counts),
          "VR", Counter(r.get("vr","unspecified") for r in rows if r.get("category")=="VR_GAME"),
          "bytes", len(data))


if __name__ == "__main__":
    merge(*map(Path, sys.argv[1:]))
