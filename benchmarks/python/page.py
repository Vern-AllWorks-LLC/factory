import sys
from pathlib import Path


def escape(text: str) -> str:
    for char, name in (("&", "&amp;"), ("<", "&lt;"), (">", "&gt;"), ('"', "&quot;"), ("'", "&#39;")):
        text = text.replace(char, name)
    return text


def body(notes: str) -> str:
    out = []
    in_list = False
    for block in notes.replace("\r\n", "\n").split("\n"):
        line = block.strip(" \t\r\n")
        item = line.startswith("- ")
        if item != in_list:
            out.append("<ul>\n" if item else "</ul>\n")
            in_list = item
        if item:
            out.append(f"<li>{escape(line[2:].strip())}</li>\n")
        elif line.startswith("# "):
            out.append(f"<h1>{escape(line[2:].strip())}</h1>\n")
        elif line:
            out.append(f"<p>{escape(line)}</p>\n")
    if in_list:
        out.append("</ul>\n")
    return "".join(out)


def main() -> int:
    if len(sys.argv) != 3:
        print("give a text file and the page to write", file=sys.stderr)
        return 2
    source, target = sys.argv[1:]
    try:
        notes = Path(source).read_bytes().decode("utf-8")
        page = (
            '<!DOCTYPE html>\n<html lang="en">\n<meta charset="utf-8">\n'
            f"<title>{escape(source)}</title>\n{body(notes)}</html>\n"
        )
        Path(target).write_text(page, "utf-8")
    except (OSError, UnicodeDecodeError) as problem:
        print(problem, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
