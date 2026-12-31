// Use Factory programs from TypeScript and JavaScript, in Node.js 18 or later.
//
//     const shop = await Program.load("shop.fact", { host: { price: () => 25 } });
//     const total = await shop.call<Result<number>>("total", { lines: [{ sku: "bolt", count: 4 }] });
//     await shop.close();
//
// It starts `factory`, from the PATH, $FACTORY, or the `factory` option.
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
import { spawn, type ChildProcessByStdio } from "node:child_process";
import type { Readable, Writable } from "node:stream";

/** A Factory Result with Text errors. */
export type Result<T> = { Ok: T } | { Err: string };

/** Authority and limits for one call. Without any, a function gets nothing but Console. */
export interface CallOptions {
  allow_read?: string;
  allow_write?: string;
  allow_env?: string[];
  allow_net?: string[];
  allow_run?: string[];
  allow_clock?: boolean;
  allow_random?: boolean;
  max_steps?: number;
  /** Megabytes. */
  max_memory?: number;
  /** Milliseconds. */
  max_time?: number;
  seed?: number;
  input?: string;
  record?: string;
  replay?: string;
}

/** A foreign function. What it throws becomes an Err in the program. */
export type HostFunction = (args: any) => unknown | Promise<unknown>;

export interface LoadOptions {
  host?: Record<string, HostFunction>;
  /** Path of the factory program. */
  factory?: string;
}

/** Everything that a call gives. */
export interface Answer<T> {
  result: T;
  stdout: string;
  stderr: string;
  effects: number;
  steps: number;
}

/** A fault, a call that was refused, or a program with errors. */
export class FactoryError extends Error {
  constructor(readonly kind: string, message: string, readonly details: unknown) {
    super(`${kind}: ${message}`);
    this.name = "FactoryError";
  }
}

interface Waiting {
  line: string[];
  resolve(answer: Answer<any>): void;
  reject(error: Error): void;
}

export class Program {
  /** JSON Schemas of the functions that can be called. */
  schema: unknown[] = [];
  private readonly waiting: Waiting[] = [];
  private ended: Error | undefined;
  private closing = false;

  private constructor(private readonly process: ChildProcessByStdio<Writable, Readable, null>, private readonly host: Record<string, HostFunction>) {}

  /** Start a program from a file. */
  static load(path: string, options: LoadOptions = {}): Promise<Program> {
    const child = spawn(options.factory ?? process.env["FACTORY"] ?? "factory", ["serve", path], { stdio: ["pipe", "pipe", "inherit"], windowsHide: true });
    const program = new Program(child, { __proto__: null, ...options.host } as unknown as Record<string, HostFunction>);
    return new Promise((resolve, reject) => {
      const fail = (error: Error): void => {
        program.end(error);
        reject(error);
      };
      child.on("error", fail);
      child.stdin.on("error", fail); // it ended while something was sent
      child.on("close", () => fail(new FactoryError("ended", "factory ended", null)));
      // Not with readline, which also ends lines at U+2028, and JSON may contain that.
      let rest = "";
      child.stdout.setEncoding("utf8");
      child.stdout.on("data", (chunk: string) => {
        const lines = (rest + chunk).split("\n");
        rest = lines.pop() ?? "";
        for (const line of lines) receive(line.endsWith("\r") ? line.slice(0, -1) : line);
      });
      const receive = (line: string): void => {
        const [kind = "", a = "", b = "", c = ""] = line.split("\t");
        if (kind === "ready") {
          program.schema = JSON.parse(a) as unknown[];
          resolve(program);
        } else if (kind === "failed") {
          const errors = JSON.parse(a) as { severity: string; code: string; message: string }[];
          const text = errors.filter((e) => e.severity === "error").map((e) => `${e.code}: ${e.message}`).join("; ");
          fail(new FactoryError("program_errors", text, errors));
        } else if (kind === "result") {
          program.next()?.resolve(JSON.parse(b) as Answer<any>);
        } else if (kind === "fault") {
          program.next()?.reject(new FactoryError(a, JSON.parse(b) as string, JSON.parse(c)));
        } else if (kind === "foreign") {
          void program.answer(a, b);
        }
      };
    });
  }

  private end(error: Error): void {
    this.ended ??= error;
    for (const w of this.waiting.splice(0)) w.reject(error);
  }

  /** Take the call that was just answered, and send the one after it. Sent
   * earlier, it would be read as the answer of a foreign function. */
  private next(): Waiting | undefined {
    const done = this.waiting.shift();
    if (this.waiting[0]) this.send(...this.waiting[0].line);
    else if (this.closing) this.process.stdin.end();
    return done;
  }

  private send(...fields: string[]): void {
    if (!this.ended) this.process.stdin.write(fields.join("\t") + "\n");
  }

  private async answer(name: string, args: string): Promise<void> {
    try {
      const f = this.host[name];
      if (!f) throw new Error(`the host has no function \`${name}\``);
      this.send("ok", JSON.stringify((await f(JSON.parse(args))) ?? null));
    } catch (e) {
      this.send("error", JSON.stringify(e instanceof Error ? e.message : String(e)));
    }
  }

  /** Call a function, and get the whole answer. Calls are answered in turn. */
  run<T = unknown>(name: string, args: Record<string, unknown> = {}, options: CallOptions = {}): Promise<Answer<T>> {
    if (this.ended ?? this.closing) return Promise.reject(this.ended ?? new FactoryError("ended", "the program was closed", null));
    if (!/^[a-z_][a-z0-9_]*$/.test(name)) return Promise.reject(new TypeError(`\`${name}\` is not the name of a function`));
    return new Promise((resolve, reject) => {
      const line = ["call", name, JSON.stringify(args), JSON.stringify(options)];
      this.waiting.push({ line, resolve, reject });
      if (this.waiting.length === 1) this.send(...line);
    });
  }

  /** Call a function, and get its result. */
  async call<T = unknown>(name: string, args: Record<string, unknown> = {}, options: CallOptions = {}): Promise<T> {
    return (await this.run<T>(name, args, options)).result;
  }

  /** End the program, once the calls so far are answered. */
  close(): Promise<void> {
    return new Promise((resolve) => {
      if (this.process.exitCode !== null || this.process.signalCode !== null) return resolve();
      this.process.once("close", () => resolve());
      this.closing = true;
      if (!this.waiting.length) this.process.stdin.end();
    });
  }
}
