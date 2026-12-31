import secrets
import sys

LETTERS = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789"


def main() -> int:
    try:
        size = int(sys.argv[1]) if len(sys.argv) > 1 else 20
    except ValueError:
        size = 0
    if not 12 <= size <= 128:
        print("give a length from 12 to 128", file=sys.stderr)
        return 2
    print("".join(secrets.choice(LETTERS) for _ in range(size)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
