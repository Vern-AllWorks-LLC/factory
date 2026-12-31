"""Made-up data for the samples, and a small server for those that use the network.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, random, socketserver, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

DELAY = 0.02  # seconds that every answer takes, as a fast network would
HOSTS = ["https://feeds.npr.org", "https://www.pbs.org", "https://geocoding-api.open-meteo.com", "https://api.open-meteo.com"]

rng = random.Random(4)
VOCABULARY = ["".join(rng.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(rng.randrange(2, 9))) for _ in range(2000)] + ["zoë's", "don't", "Über"]


def words(size, seed):
    r = random.Random(seed)
    lines = [" ".join(r.choice(VOCABULARY) for _ in range(10)).capitalize() + "." for _ in range(size)]
    return "\n".join(lines) + "\n"


def notes(size):
    r = random.Random(5)
    lines = []
    for i in range(size):
        text = " ".join(r.choice(VOCABULARY) for _ in range(8)) + r.choice(["", " <b>", " & more", ' "x"', " it's"])
        lines.append(("# " if i % 50 == 0 else "- " if i % 5 < 3 else "") + text if i % 7 else "")
    return "\n".join(lines)


def tasks(count):
    return json.dumps([{"title": f"task {i} & more", "done": i % 3 == 0} for i in range(count)], separators=(",", ":")) + "\n"


def feed(seed):
    r = random.Random(seed)
    items = ""
    for i in range(20):
        title = " ".join(r.choice(VOCABULARY[:2000]) for _ in range(9)) if i else "The same story everywhere"
        title = f"<![CDATA[{title} <3]]>" if i % 5 == 4 else f"{title} &amp; &quot;more&quot; &#39;news&#39;"
        items += f"<item>\n<title>{title}</title><description>{'text ' * 60}</description><pubDate>Mon</pubDate><link>https://example.com/{seed}/{i}?a=1&amp;b=2</link></item>\n"
    return f'<?xml version="1.0" encoding="UTF-8"?><rss><channel><title>Not a story</title>{items}</channel></rss>'


PLACES = [
    {"id": 1, "name": "Exampleton", "latitude": 40.71427, "longitude": -74.00597, "country": "United States", "admin1": "Ohio", "postcodes": [f"{n:05}" for n in range(1, 300)]},
    {"id": 2, "name": "Exampleton", "latitude": 44.1, "longitude": -70, "country": "United States", "admin1": "Maine"},
    {"id": 3, "name": "Exampleton", "latitude": -3, "longitude": 4.25, "country": "Exampleton"},
]
DAILY = {
    "time": [f"2030-01-0{n}" for n in range(1, 6)],
    "weather_code": [0, 3, 45, 71, 95],
    "temperature_2m_max": [44.3, 42.6, 41.9, 32, 12.2],
    "temperature_2m_min": [30.1, 31.3, 33.8, -4.2, -9.7],
    "precipitation_probability_max": [0, 5, 46, None, 100],
}
PAGE = "<html>" + "".join(f'<p>text <a href="/ok/{n}?a=1&amp;b=2">a</a> <a href="/ok/{n}?a=1&amp;b=2#part">b</a></p>\n' for n in range(38)) + '<a href="/missing">c</a> <a href="/moved">d</a> <a href="//other.test/">e</a> <a href="https://example.com/">f</a></html>'


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    # Send an answer in one piece. In two, reused connections would wait 40 ms for a
    # confirmation, and programs that reuse them would look slow.
    wbufsize = -1
    disable_nagle_algorithm = True

    def answer(self):
        time.sleep(DELAY)
        url = urlsplit(self.path)
        query = parse_qs(url.query)
        status, kind, body = 200, "text/html", "ok"
        if url.path.endswith("/v1/search"):
            found = PLACES if query["name"][0] in ("Exampleton", "00007") else []
            kind, body = "application/json", json.dumps({"results": found, "generationtime_ms": 0.1} if found else {"generationtime_ms": 0.1})
        elif url.path.endswith("/v1/forecast"):
            good = query["daily"][0].startswith("weather_code,") and query["forecast_days"] == ["5"] and "." in query["latitude"][0]
            status, kind, body = 200 if good else 400, "application/json", json.dumps({"latitude": 1.5, "elevation": 32.0, "daily_units": {"time": "iso8601"}, "daily": DAILY})
        elif url.path.startswith("/feeds.npr.org") or url.path.startswith("/www.pbs.org"):
            kind, body = "text/xml;charset=UTF-8", feed(url.path)
        elif url.path == "/links":
            body = PAGE
        elif url.path == "/missing":
            status = 404
        elif url.path == "/moved":
            status = 301
        data = body.encode()
        self.send_response(status)
        self.send_header("content-type", kind)
        self.send_header("content-length", str(len(data)))
        if status == 301:
            self.send_header("location", "/missing")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    do_GET = do_HEAD = answer

    def log_message(self, *_):
        pass


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64

    def server_bind(self):  # without looking up the name of this machine
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]


def serve():
    """Start the server, and return its address."""
    server = Server(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_port}"
