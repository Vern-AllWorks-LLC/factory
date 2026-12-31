import json
import sys
from pathlib import Path

STORE = Path("todo.json")


def act(args: list[str]) -> list[dict]:
    tasks = json.loads(STORE.read_text("utf-8")) if STORE.exists() else []
    command = args[0] if args else "list"
    if command == "list":
        return tasks
    if command == "add":
        title = " ".join(args[1:]).strip()
        if not title:
            raise ValueError("say what is to be done")
        tasks.append({"title": title, "done": False})
    elif command == "done":
        number = args[1] if len(args) > 1 else ""
        if not number.isdecimal() or not 1 <= int(number) <= len(tasks):
            raise ValueError(f"no task has the number {number}")
        tasks[int(number) - 1]["done"] = True
    else:
        raise ValueError("use add, done or list")
    STORE.write_text(json.dumps(tasks, ensure_ascii=False, separators=(",", ":")) + "\n", "utf-8")
    return tasks


def main() -> int:
    try:
        tasks = act(sys.argv[1:])
    except (ValueError, OSError) as problem:
        print(problem, file=sys.stderr)
        return 1
    for i, task in enumerate(tasks, 1):
        print(f"[{'x' if task['done'] else ' '}] {i}. {task['title']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
