import html
import sys
import time
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor

PATIENCE = 10


class Stay(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_):
        return None


opener = urllib.request.build_opener(Stay)


def fetch(method: str, url: str) -> tuple[int, bytes]:
    try:
        with opener.open(urllib.request.Request(url, method=method), timeout=PATIENCE) as reply:
            return reply.status, reply.read()
    except urllib.error.HTTPError as reply:
        return reply.code, reply.read()


def links(page: str, host: str) -> list[str]:
    found: dict[str, None] = {}
    for piece in page.split('href="')[1:]:
        url = html.unescape(piece.split('"')[0]).split("#")[0]
        if url.startswith("/") and not url.startswith("//"):
            url = host + url
        if url.startswith(host + "/"):
            found[url] = None
    return list(found)


def main() -> int:
    page = sys.argv[1] if len(sys.argv) > 1 else ""
    try:
        _, body = fetch("GET", page)
    except (OSError, ValueError) as problem:
        print(problem, file=sys.stderr)
        return 2
    found = links(body.decode("utf-8", "replace"), "/".join(page.split("/")[:3]))
    deadline = time.monotonic() + PATIENCE * 6

    def judge(url: str) -> str:
        if time.monotonic() > deadline:
            return "no answer in time"
        try:
            status, _ = fetch("HEAD", url)
        except OSError as problem:
            return str(problem)
        return "ok" if status < 400 else f"status {status}"

    with ThreadPoolExecutor(8) as pool:
        verdicts = list(pool.map(judge, found))
    for verdict, url in zip(verdicts, found):
        print(f"{verdict}  {url}")
    broken = sum(v != "ok" for v in verdicts)
    print(f"{len(found)} links, {broken} broken")
    return min(broken, 1)


if __name__ == "__main__":
    sys.exit(main())
