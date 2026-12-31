import { readFileSync, writeFileSync } from "node:fs";

interface Task {
  title: string;
  done: boolean;
}

const store = "todo.json";

function load(): Task[] {
  try {
    return JSON.parse(readFileSync(store, "utf8"));
  } catch (problem) {
    if ((problem as NodeJS.ErrnoException).code === "ENOENT") return [];
    throw problem;
  }
}

function act(args: string[]): Task[] {
  const tasks = load();
  const command = args[0] ?? "list";
  if (command === "list") return tasks;
  if (command === "add") {
    const title = args.slice(1).join(" ").trim();
    if (!title) throw new Error("say what is to be done");
    tasks.push({ title, done: false });
  } else if (command === "done") {
    const task = /^\d+$/.test(args[1] ?? "") ? tasks[Number(args[1]) - 1] : undefined;
    if (!task) throw new Error(`no task has the number ${args[1] ?? ""}`);
    task.done = true;
  } else {
    throw new Error("use add, done or list");
  }
  writeFileSync(store, JSON.stringify(tasks) + "\n");
  return tasks;
}

try {
  act(process.argv.slice(2)).forEach((task, i) => console.log(`[${task.done ? "x" : " "}] ${i + 1}. ${task.title}`));
} catch (problem) {
  console.error((problem as Error).message);
  process.exitCode = 1;
}
