import secrets
import sys


def main() -> int:
    number = secrets.randbelow(100) + 1
    print("I am thinking of a number from 1 to 100.")
    tries = 0
    while tries < 10:
        line = sys.stdin.readline()
        if not line:
            return 1
        try:
            guess = int(line)
        except ValueError:
            print("That is not a number.")
            continue
        tries += 1
        if guess < number:
            print("Too low.")
        elif guess > number:
            print("Too high.")
        else:
            print(f"Right, after {tries}!")
            return 0
    print(f"It was {number}.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
