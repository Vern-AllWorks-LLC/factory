import sys

MOST = 999


def bottles(n: int) -> str:
    if n == 0:
        return "no more bottles of beer"
    return "1 bottle of beer" if n == 1 else f"{n} bottles of beer"


def verse(n: int) -> str:
    it = "it" if n == 1 else "one"
    return (
        f"{bottles(n)} on the wall, {bottles(n)}.\n"
        f"Take {it} down and pass it around, {bottles(n - 1)} on the wall.\n"
    )


def main() -> int:
    try:
        start = int(sys.argv[1]) if len(sys.argv) > 1 else 99
    except ValueError:
        start = -1
    if not 0 <= start <= MOST:
        print(f"give a number from 0 to {MOST}", file=sys.stderr)
        return 2
    for n in range(start, 0, -1):
        print(verse(n))
    print("No more bottles of beer on the wall, no more bottles of beer.")
    print(f"Go to the store and buy some more, {bottles(start)} on the wall.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
