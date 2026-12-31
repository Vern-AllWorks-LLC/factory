import html
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor

SOURCES = [
    ("NPR News", "https://feeds.npr.org/1001/rss.xml"),
    ("NPR National", "https://feeds.npr.org/1003/rss.xml"),
    ("PBS NewsHour", "https://www.pbs.org/newshour/feeds/rss/headlines"),
]


def content(xml: str, name: str) -> str:
    _, found, rest = xml.partition(f"<{name}>")
    inside, closed, _ = rest.partition(f"</{name}>")
    if not found or not closed:
        return ""
    inside = inside.strip()
    if "<![CDATA[" in inside:
        inside = inside.partition("<![CDATA[")[2].partition("]]>")[0]
    else:
        inside = html.unescape(inside)
    # Control characters can do more in a terminal than show.
    return "".join(" " if ord(c) < 32 or 127 <= ord(c) < 160 else c for c in inside).strip()


def gather(url: str) -> list[tuple[str, str]] | Exception:
    try:
        with urllib.request.urlopen(url, timeout=15) as reply:
            xml = reply.read().decode("utf-8")
    except (OSError, UnicodeDecodeError) as problem:
        return problem
    stories = []
    for piece in xml.split("<item>")[1:]:
        item, closed, _ = piece.partition("</item>")
        title = content(item, "title") if closed else ""
        if title:
            stories.append((title, content(item, "link")))
    return stories


def main() -> int:
    try:
        count = int(sys.argv[1]) if len(sys.argv) > 1 else 5
    except ValueError:
        count = 0
    if count < 1:
        print("give the number of headlines, such as 5", file=sys.stderr)
        return 2
    with ThreadPoolExecutor(8) as pool:
        pages = list(pool.map(gather, [url for _, url in SOURCES]))
    seen: set[str] = set()
    failures = 0
    for (name, _), page in zip(SOURCES, pages):
        print(name)
        if isinstance(page, Exception):
            print(f"  {page}", file=sys.stderr)
            failures += 1
            continue
        for title, link in [s for s in page if s[0] not in seen][:count]:
            print(f"  {title}\n    {link}")
            seen.add(title)
    return 1 if failures == len(SOURCES) else 0


if __name__ == "__main__":
    sys.exit(main())
