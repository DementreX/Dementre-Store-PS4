"""Generate the offline PS4 catalog from cached public Love Games HTML."""
import json
import pathlib
import re
import sys
from collections import Counter
from love_games_pages import ORIGIN, SECTIONS, parse, entries, last_page

def clean(value):
    return " ".join(value.split())

def field(text, regex):
    m = re.search(regex, text, re.I)
    return clean(m.group(1)) if m else ""

def version(text):
    if not text:
        return ""
    major, minor = text.split(".")
    return f"{int(major)}.{int(minor):02}"

# PS4 releases with missing or misleading headset fields. Never infer PS VR
# support from a mention of VR in another platform's description.
NON_PSVR = {"19548", "19015", "10264", "15501"}  # GT7, Playroom, Slime Rancher, Tin Hearts
OPTIONAL = {"21318", "19884", "14167", "11864", "10807", "10471", "7021"}
OPTIONAL_IDS = {"CUSA03842", "CUSA05716", "CUSA18201", "CUSA18210", "CUSA13643"}
REQUIRED = set("""
19230 19058 6167 6166 6163 18547 17872 16469 14751 14739 14724 14719 13737 13715
13180 13147 12997 10931 10791 10787 10786 10785 10645 10542 10465 10405 10308
10301 10293 10222 10210 9406 7363 6883 6336 6195 6194
""".split())


def vr_mode(num, code, story):
    if num in NON_PSVR:
        return ""
    if num in REQUIRED:
        return "required"
    if num in OPTIONAL or code in OPTIONAL_IDS:
        return "optional"
    mode = field(story, r"(?:Playstation|PS4?|Шлем)\s*VR\s*[:\-]\s*(Требуется|Поддерживается)\b")
    return {"требуется":"required", "поддерживается":"optional"}.get(mode.casefold(), "")


def card(root, num, entry, vr_section):
    file = root / (num+".html")
    detail = parse(file.read_bytes()) if file.exists() else None
    def read(xpath):
        return clean(detail.xpath("string("+xpath+")")) if detail is not None else ""
    title = read("//meta[@name='title']/@content") or clean(entry.xpath("string(.//div[@class='titl'])"))
    title = re.sub(r"^[\[{]PS4(?:\s*VR(?:\s+Only|\s*\+\s*PS Move)?)?[\]}]\s*","",title,flags=re.I).strip()
    title = re.sub(r"^\[VR Compatible\]\s*","",title,flags=re.I)
    if num=="18547" and title.startswith("Batman: Arkham (CUSA05340)"):
        title=title.replace("Batman: Arkham ", "Batman: Arkham VR ")
    story = read("//div[contains(@class,'fstory-content')]")
    desc = read("//meta[@name='description' and normalize-space(@content)]/@content")
    if not desc:
        desc = field(story, r"Описание\s*:\s*(.{12,450})")
    if len(desc)>550:
        desc = desc[:547].rsplit(" ",1)[0]+"…"
    code = field(title,r"\b([A-Z]{4}-?\d{5})\b") or field(story,r"Код (?:диска|игры)\s*:\s*([A-Z]{4}-?\d{5})\b")
    code = code.replace("-","").upper()
    ver = version(field(title,r"[\[(]v?(\d{1,2}\.\d{1,2})[\])]") or field(story,r"Версия игры\s*:\s*v?(\d{1,2}\.\d{1,2})\b"))
    fw = version(field(story,r"(?:Минимальная|Требуемая) версия прошивки\s*:\s*(\d{1,2}\.\d{1,2})\b"))
    region = field(story,r"Регион(?: игры)?\s*:\s*(EUR|USA|JPN|ASIA|RUS|RF)\b").upper()
    short = re.split(r"\s*(?:\([A-Z]{4}-?\d{5}\)|[\[(]v?\d{1,2}\.\d{1,2}[\])])", title, maxsplit=1,flags=re.I)[0].strip()
    img = read("//link[@rel='image_src']/@href") or entry.xpath("string(.//div[@id='imag']/img/@src)")
    img = img.removeprefix(ORIGIN)
    cover = ORIGIN+img if re.fullmatch(r"/_ld/[0-9]+/[a-zA-Z0-9_.-]+\.(?:png|jpe?g|webp)",img,re.I) else ""
    data = dict(title=short or title,title_id=code,version=ver,min_fw=fw,region=region,description=desc,cover=cover)
    mode = vr_mode(num,code,story)
    if mode:
        data["vr"]=mode
    if mode or (vr_section and num not in NON_PSVR):
        data["category"]="VR_GAME"
    size = field(read("//a[contains(@class,'download_button_like_stat')]"),r"Размер раздачи:\s*([0-9.,]+\s*[A-Za-zА-Яа-я]{1,3})")
    label = "Love Games #"+num+("  "+size if size else "")
    links = []
    if detail is not None:
        for link in detail.xpath("//a[@href]/@href"):
            if link in ("/load/0-0-0-"+num+"-20",ORIGIN+"/load/0-0-0-"+num+"-20"):
                links = [dict(url=ORIGIN+"/load/0-0-0-"+num+"-20",label=label)]
                break
    data["choices"]=links
    return {k:v for k,v in data.items() if v}

def title_key(name):
    name = re.sub(r"\[[^]]+\]", " ", name)
    name = re.sub(r"^a ", "", name.casefold()).replace("&", "and")
    return re.sub(r"[\W_]+", "", name)


def generate(root):
    listings, vr_ids, groups, stats = {}, set(), {}, Counter()
    for prefix,base in SECTIONS.items():
        count=last_page(parse((root/(prefix+"1.html")).read_bytes()),base)
        for page in range(1,count+1):
            document = parse((root/f"{prefix}{page}.html").read_bytes())
            rows = {n:e for n,_,e in entries(document) if n!="13678"}
            if not rows:
                raise ValueError(f"No records on {prefix}{page}")
            if prefix=="vr-page":
                vr_ids.update(rows)
            for num,entry in rows.items():
                listings.setdefault(num,entry)
    for num,entry in listings.items():
        g=card(root,num,entry,num in vr_ids)
        if (root/(num+".html")).exists():
            stats["read"]+=1
        for key in ["description","cover","choices"]:
            stats[key]+=bool(g.get(key))
        key=(g.get("title_id") or g["title"],g.get("version"),g.get("region"),title_key(g["title"]))
        existing=groups.setdefault(key,g)
        if existing is not g:
            existing.setdefault("choices",[]).extend(g.get("choices",[]))
            for k,v in g.items():
                existing.setdefault(k,v)
    # Retain previously curated records and the pinned direct The Exit 8 file.
    for entry in parse(pathlib.Path("catalog/ps4-index.html").read_bytes()).xpath("//*[@data-game-title]"):
        old={k:entry.get("data-"+a) for k,a in [("title","game-title"),("title_id","title-id"),("version","version"),("description","description"),("min_fw","min-fw"),("cover","cover"),("category","category")] if entry.get("data-"+a)}
        if old["title"].startswith(("[PS VR Only]", "ARK Park VR Update", "ASTRO BOT Rescue Mission VR")):
            old.update(category="VR_GAME",vr="required")
        if old["title"].startswith("[PS VR] DiRT Rally"):
            old.update(category="VR_GAME",vr="optional")
        if old["title"]=="ASTRO BOT Rescue Mission VR [DUPLEX]":
            old.update(title_id="CUSA12392",version="1.04")
        key=old.get("title_id") or old["title"]
        same=[g for (name,ver,_,_),g in groups.items() if name==key and ver==old.get("version")]
        if not same and not old.get("title_id") and not old.get("version"):
            matches=[g for g in groups.values() if title_key(g["title"])==title_key(old["title"])]
            if matches:
                same=matches
        if not same:
            groups[(key,old.get("version"),None,title_key(old["title"]))]=old
            same=[old]
        for g in same:
            for k,v in old.items():
                g.setdefault(k,v)
            if entry.get("data-torrent-url"):
                for option in g.get("choices",[]):
                    if option["url"].endswith("-19458-20"):
                        option.update(url=entry.get("data-torrent-url"),sha256=entry.get("data-torrent-sha256"))
    for g in groups.values():
        if re.search(r"\b(?:PS\s*)?VR\b",g["title"],re.I):
            g["category"]="VR_GAME"
    cards=sorted(groups.values(),key=lambda g:g["title"].casefold())
    print(len(vr_ids),len(listings),dict(stats),len(cards),sum(len(g.get("choices",[])) for g in cards),
          "max options",max(len(g.get("choices",[])) for g in cards))
    return cards

if __name__=="__main__":
    data=generate(pathlib.Path(sys.argv[1]))
    with open(sys.argv[2],"w",encoding="utf-8") as out:
        for row in [dict(schema=1,count=len(data)),*data]:
            print(json.dumps(row,ensure_ascii=False,separators=(",",":")),file=out)
