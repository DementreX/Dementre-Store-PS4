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
BASE = "/load/igry_dlja_konsolej/igry_dlja_playstation_4/"
DETAIL = re.compile(BASE + r"[A-Za-z0-9_-]+/42-1-0-([0-9]+)")
LIMIT = 2 * 1024 * 1024


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


def parse(data):
    return html.fromstring(data, parser=html.HTMLParser(encoding="utf-8", no_network=True))


def entries(page):
    for entry in page.xpath("//div[starts-with(@id, 'entryID')]"):
        for anchor in entry.xpath(".//div[@class='titl']/a[@href]"):
            match = DETAIL.fullmatch(anchor.get("href"))
            if match and match[1] == entry.get("id")[7:]:
                yield match[1], anchor.get("href"), entry


def last_page(page):
    pages = page.xpath("//span[@class='pagesBlockuz1']/a/@href")
    return max(int(p.split("-")[-1]) for p in pages if re.fullmatch(BASE + r"42-[0-9]+", p))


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

    first = parse(request(("page1",BASE+"42")))
    count = last_page(first)
    if not 1<=count<=500:
        raise ValueError("unexpected pagination")
    with futures.ThreadPoolExecutor(max_workers=4) as pool:
        items = [("page"+str(i), BASE+"42"+("-"+str(i) if i>1 else "")) for i in range(1,count+1)]
        cards = {}
        for data in pool.map(request, items):
            if data:
                cards.update({i:p for i,p,_ in entries(parse(data)) if i!="13678"})
        print("Pages",count,"unique game entries",len(cards),flush=True)
        for i,_ in enumerate(pool.map(request,cards.items()),1):
            if i%100==0:
                print("Processed",i,flush=True)


if __name__=="__main__":
    collect(pathlib.Path(sys.argv[1]))
