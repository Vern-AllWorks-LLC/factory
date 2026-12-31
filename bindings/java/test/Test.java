// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
import com.vernallworks.factory.FactoryException;
import com.vernallworks.factory.Program;

public class Test {
    static void expect(String what, Object got, Object want) {
        if (!got.equals(want)) {
            System.out.println("FAIL java " + what + ": " + got + ", wanted " + want);
            System.exit(1);
        }
    }

    static String error(Runnable r) {
        try {
            r.run();
            return "";
        } catch (FactoryException e) {
            return e.details();
        }
    }

    public static void main(String[] args) throws Exception {
        String folder = args.length > 0 ? args[0] : "tests/embed";
        try (Program shop = Program.load(folder + "/shop.fact")) {
            expect("result", shop.call("divide", "{\"a\": 7, \"b\": 2}"), "3");
            expect("text", shop.call("greet", "{\"name\": \"\uD83D\uDE42\"}"), "\"HELLO \uD83D\uDE42!\"");
            expect("fault", error(() -> shop.call("divide", "{\"a\": 7, \"b\": 0}")).contains("requires_failed"), true);
            shop.setHost((function, arguments) -> {
                if (!function.equals("price") || !arguments.contains("bolt")) {
                    throw new IllegalArgumentException("no such item \uD83D\uDE42");
                }
                return "25";
            });
            expect("host", shop.call("total", "{\"lines\": [{\"sku\": \"bolt\", \"count\": 4}]}"), "{\"Ok\":100}");
            expect("host error", shop.call("total", "{\"lines\": [{\"sku\": \"x\", \"count\": 4}]}"), "{\"Err\":\"no such item \uD83D\uDE42\"}");
            expect("options", shop.call("read", "{\"path\": \"money.fact\"}", "{\"allow_read\": \"" + folder.replace('\\', '/') + "\"}").contains("shout"), true);
            Thread[] threads = new Thread[8];
            int[] wrong = {0};
            for (int i = 0; i < threads.length; i++) {
                int n = i;
                threads[i] = new Thread(() -> {
                    for (int k = 0; k < 20; k++) {
                        String r = shop.call("total", "{\"lines\": [{\"sku\": \"bolt\", \"count\": " + n + "}]}");
                        if (!r.equals("{\"Ok\":" + 25 * n + "}")) {
                            synchronized (wrong) {
                                wrong[0]++;
                            }
                        }
                    }
                });
                threads[i].start();
            }
            for (Thread t : threads) {
                t.join();
            }
            expect("threads", wrong[0], 0);
        }
        try (Program p = Program.fromText("m.fact", "import a from \"a.fact\"; fn f() -> Int { return a.one(); }", "{\"a.fact\": \"fn one() -> Int { return 1; }\"}")) {
            expect("modules", p.call("f", "{}"), "1");
        }
        expect("errors", error(() -> Program.fromText("m.fact", "fn f() -> Int { return x; }", "{}")).contains("UNKNOWN_NAME"), true);
        System.out.println("java: all passed");
    }
}
