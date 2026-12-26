"""Fetch only public PS4 listings and HTML detail pages. No redirects, sign-in or download actions."""
import concurrent.futures
import json
import re
import sys
import threading
import time
import urllib.request
from pathlib import Path
from urllib.parse import urljoin, urlsplit
from urllib.robotparser import RobotFileParser
from love_games_pages import NoRedirect, parse
from tracker_catalog import document

USER_AGENT = "DementreStore-Catalog/1.0"
ROOTS = {
    "ptg": "https://playtogames.net/platform/ps4/",
    "all": "https://all-tor.ru/console-games/playstation-4/",
    "rutor": "https://rutor.info/search/0/8/000/0/PS4",
    "rutracker": "https://rutracker.org/forum/index.php",
    "nnm": "https://nnmclub.to/forum/index.php",
    "pirate": "https://pirategames.ru/",
    "coop": "https://coop-gamers.ru/",
}


def public_topics(root, source, get):
    """Follow public PS4 sections only. Never log in, follow mirrors or probe IDs."""
    base = ROOTS[source]
    host = urlsplit(base).netloc
    forum = source in ("rutracker","nnm")
    pending = [base]
    seen = set()
    topics = {}
    while pending and len(seen)<150 and len(topics)<4000:
        page = pending.pop(0)
        if page in seen:
            continue
        seen.add(page)
        path = get((f"{source}-list-{len(seen)}",page))
        if not path:
            raise SystemExit("Section unavailable. Keep previous index.")
        tree = document(path)
        for a in tree.xpath("//a[@href]"):
            url = urljoin(page,a.get("href")).split("#")[0]
            loc = urlsplit(url)
            if loc.scheme!="https" or loc.netloc!=host or len(url)>1024:
                continue
            title = " ".join(a.itertext()).strip()
            ps4 = re.search(r"\b(?:PS\s*4|PlayStation\s*4)\b",title,re.I)
            if forum:
                section = re.fullmatch(r"/forum/viewforum\.php\?f=\d+(?:&start=\d+)?",loc.path+"?"+loc.query)
                topic = re.fullmatch(r"/forum/viewtopic\.php\?t=(\d+)",loc.path+"?"+loc.query)
            else:
                section = not loc.query and re.fullmatch(r"/(?:[\w-]+/)*[\w-]*(?:ps4|playstation-4)[\w-]*/(?:page/\d+/)?",loc.path,re.I)
                topic = not loc.query and re.fullmatch(r"/(?:[\w-]+/)*(\d+)-[\w%.-]+\.html",loc.path)
            if section and (ps4 or (page!=base and title.isdigit() and
                                     url.split("&start=")[0].split("/page/")[0].rstrip("/")==page.split("&start=")[0].split("/page/")[0].rstrip("/"))):
                if url not in seen and url not in pending and len(pending)<150:
                    pending.append(url)
            elif ps4 and topic and len(topics)<4000:
                topics[source+"-card-"+topic[1]]=url
    for job in topics.items():
        get(job)
    if topics:
        (root/(source+"-index.json")).write_text(json.dumps(topics,indent=2))
    print("Sections",len(seen),"PS4 topics",len(topics))


def collect(root, source):
    base = ROOTS[source]
    halt = threading.Event()
    gate = threading.Lock()
    last = 0.0
    rules = None
    interval = 3.1 if source=="rutor" else 0.31
    if source not in ("ptg","all","rutor"):
        # Fail closed when public crawling permissions cannot be determined.
        rules = RobotFileParser()
        req = urllib.request.Request(urljoin(base,"/robots.txt"),headers={"User-Agent":USER_AGENT})
        with urllib.request.build_opener(NoRedirect).open(req, timeout=18) as res:
            data=res.read(512001)
            if len(data)>512000 or res.headers.get_content_type()!="text/plain":
                raise SystemExit("Robots unavailable")
            rules.parse(data.decode().splitlines())
        interval = max(3.1, rules.crawl_delay(USER_AGENT) or 0)
        last = time.monotonic()

    def get(job):
        nonlocal last
        name, url = job
        if rules and not rules.can_fetch(USER_AGENT,url):
            return None
        dest = root / (name + ".html")
        if dest.exists():
            return dest
        with gate:
            if halt.is_set():
                return None
            time.sleep(max(0, last + interval - time.monotonic()))
            last = time.monotonic()
        try:
            req = urllib.request.Request(url, headers={"User-Agent":USER_AGENT})
            with urllib.request.build_opener(NoRedirect).open(req, timeout=18) as res:
                data = res.read(2097153)
                if len(data)>2097152 or res.headers.get_content_type()!="text/html":
                    raise ValueError("unexpected HTML")
                if b"cf-chl-" in data or b"challenge-platform" in data and b"Just a moment" in data:
                    halt.set()
                    raise ValueError("challenge")
            tmp = dest.with_suffix(".tmp")
            tmp.write_bytes(data)
            tmp.replace(dest)
            return dest
        except (OSError,ValueError) as err:
            if getattr(err,"code",0) in (401,403,429,451):
                halt.set()
            print(name,str(err),flush=True)
            return None

    if rules:
        public_topics(root,source,get)
        return

    def page(i):
        if source=="rutor":
            return f"rutor-list-{i}",base.replace("/search/0/",f"/search/{i-1}/")
        return f"{source}-{i}",base+(f"page/{i}/" if i>1 else "")

    first=get(page(1))
    if not first:
        raise SystemExit("Listing blocked")
    tree=parse(first.read_bytes())
    count=max([1]+[int(n) for u in tree.xpath("//a/@href") for n in re.findall(
        re.escape(base)+r"page/(\d+)/",urljoin(base,u))])
    if not 1<=count<=300:
        raise ValueError("unexpected pagination")
    index={}
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        requests=list(map(page,range(1,count+1)))
        if source=="rutor":
            # The search index includes PC releases and trailers mentioning
            # PS4 in body text. Never treat those mentions as platform tags.
            for term in ("010/0/PS4","000/0/PlayStation","010/0/CUSA","000/0/PSVR"):
                requests.append(("rutor-extra-"+term.split("/")[-1],base.rsplit("000/",1)[0]+term))
        for path in pool.map(get,requests):
            if not path:
                continue
            doc=parse(path.read_bytes())
            if source=="ptg":
                for item in doc.xpath("//article[contains(@class,'platform-ps4') and starts-with(@id,'post-')]"):
                    u=item.xpath("string(.//h2/a/@href)")
                    n=item.get("id")[5:]
                    if n.isdigit() and re.fullmatch(r"https://playtogames\.net/games/[\w%.-]+/",u):
                        index["ptg-card-"+n]=u
            elif source=="all":
                for u in doc.xpath("//div[contains(@class,'card posts')]//a[@class='text-dark']/@href"):
                    m=re.fullmatch(r"https://all-tor\.ru/console-games/(\d+)-[\w%.-]+\.html",u)
                    if m:
                        index["all-card-"+m[1]]=u
            else:
                for a in doc.xpath("//*[@id='index']//a[starts-with(@href,'/torrent/')]"):
                    title=" ".join(a.itertext())
                    if not re.search(r"\b(?:PS\s*4|PlayStation\s*4)\b",title,re.I):
                        continue
                    if re.search(r"\b(?:PC|XBOX|PS5|PS3|Трейлер|Gameplay)\b",title,re.I):
                        continue
                    u=a.get("href")
                    m=re.fullmatch(r"/torrent/(\d+)(?:/[\w%.-]+)*",u)
                    if m:
                        index["rutor-card-"+m[1]]=urljoin(base,u)
        (root/(source+"-index.json")).write_text(json.dumps(index,indent=2))
        print("Pages",len(requests),"cards",len(index),flush=True)
        for i,path in enumerate(pool.map(get,index.items()),1):
            if halt.is_set():
                raise SystemExit("Access limited")
            if i%100==0:
                print("Read",i,flush=True)
        if source=="all":
            # Only public HTML magnet pages linked by the corresponding post.
            # Never follow external file hosts or the site's download counters.
            pages=[]
            for name in index:
                num=name.split("-")[-1]
                dest=f"/cnt.php?post={num}"
                card=root/(name+".html")
                if card.exists() and dest in parse(card.read_bytes()).xpath("//a[contains(@class,'btn-magnet-link')]/@href"):
                    pages.append(("all-mag-"+num,urljoin(base,dest)))
            print("Public magnet pages",sum(bool(p) for p in pool.map(get,pages)),flush=True)


if __name__=="__main__":
    cache=Path(sys.argv[1])
    cache.mkdir(exist_ok=True,parents=True)
    collect(cache,sys.argv[2])
