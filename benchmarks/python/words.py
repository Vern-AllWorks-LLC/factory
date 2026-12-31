import re
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

WORD = re.compile("[a-z'\u00c0-\U0010ffff]+")
LOWER = str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz")


def read(name: str) -> str | Exception:
    try:
        return Path(name).read_text("utf-8")
    except (OSError, UnicodeDecodeError) as problem:
        return problem


def main() -> int:
    counts: Counter[str] = Counter()
    status = 0
    with ThreadPoolExecutor(8) as pool:
        for page in pool.map(read, sys.argv[1:]):
            if isinstance(page, Exception):
                print(page, file=sys.stderr)
                status = 1
            else:
                counts.update(WORD.findall(page.translate(LOWER)))
    for word, times in sorted(counts.items(), key=lambda c: (-c[1], c[0]))[:10]:
        print(times, word)
    return status


if __name__ == "__main__":
    sys.exit(main())
