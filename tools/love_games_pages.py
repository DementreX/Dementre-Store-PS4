"""Cache public PS4 pages for the bundled catalog. Never crawl download counters."""
import concurrent.futures as futures
import pathlib
import re
import sys
import threading
import time
import urllib.error
import urllib.request
from lxml import html

ORIGIN = "https://love-games1.net"
SECTIONS = {
    "page": "/load/igry_dlja_konsolej/igry_dlja_playstation_4/42",
    "vr-page": "/load/igry_dlja_konsolej/playstation_4_vr/43",
}
# The same PS4 page can also be listed under PS VR (and vice versa).
DETAIL = [re.compile(re.escape(base[:-2])+r"[A-Za-z0-9_-]+/"+base[-2:]+r"-1-0-([0-9]+)")
          for base in SECTIONS.values()]
LIMIT = 2 * 1024 * 1024


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


def parse(data):
    return html.fromstring(data, parser=html.HTMLParser(encoding="utf-8", no_network=True))


def entries(page):
    for entry in page.xpath("//div[starts-with(@id, 'entryID')]"):
        for anchor in entry.xpath(".//div[@class='titl']/a[@href]"):
            for pattern in DETAIL:
                match = pattern.fullmatch(anchor.get("href"))
                if match and match[1] == entry.get("id")[7:]:
                    yield match[1], anchor.get("href"), entry
                    break


def last_page(page, base):
    pages = page.xpath("//span[@class='pagesBlockuz1']/a/@href")
    count = max(int(p.split("-")[-1]) for p in pages if re.fullmatch(re.escape(base) + r"-[0-9]+", p))
    if not 1<=count<=500:
        raise ValueError("unexpected pagination")
    return count


def collect(root):
    root.mkdir(exist_ok=True, parents=True)
    gate = threading.Lock()
    stopped = threading.Event()
    last = 0.0

    def request(item):
        nonlocal last
        stem, path = item
        dest = root / (stem + ".html")
        if dest.exists():
            return dest.read_bytes()
        for attempt in range(2):
            with gate:
                if stopped.is_set():
                    raise RuntimeError("Paused after site access limit")
                time.sleep(max(0, last + 0.25 - time.monotonic()))
                last = time.monotonic()
            try:
                req = urllib.request.Request(ORIGIN + path, headers={"User-Agent": "DementreStore-Catalog/1.0"})
                with urllib.request.build_opener(NoRedirect).open(req, timeout=16) as res:
                    data = res.read(LIMIT+1)
                    if len(data)>LIMIT or res.headers.get_content_type()!="text/html":
                        raise ValueError("unexpected HTML response")
                    if b"entryID" not in data and b"fstory-h1" not in data:
                        raise ValueError("unexpected markup")
                    dest.with_suffix(".tmp").write_bytes(data)
                    dest.with_suffix(".tmp").replace(dest)
                    return data
            except (OSError,ValueError) as err:
                status = getattr(err,"code",0)
                if status in {401,403,429}:
                    stopped.set()
                    raise
                if attempt or status in {301,302,404,410}:
                    print(stem, str(err), flush=True)
                    return None
                time.sleep(2)

    with futures.ThreadPoolExecutor(max_workers=4) as pool:
        cards = {}
        for prefix,base in SECTIONS.items():
            count = last_page(parse(request((prefix+"1",base))),base)
            items = [(prefix+str(i),base+("-"+str(i) if i>1 else "")) for i in range(1,count+1)]
            section = {}
            for data in pool.map(request,items):
                if data:
                    section.update({i:p for i,p,_ in entries(parse(data)) if i!="13678"})
            cards.update(section)
            print(prefix,count,"entries",len(section),"total unique",len(cards),flush=True)
        for i,_ in enumerate(pool.map(request,cards.items()),1):
            if i%100==0:
                print("Processed",i,flush=True)


if __name__=="__main__":
    collect(pathlib.Path(sys.argv[1]))
