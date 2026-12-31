// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
#include <cstdio>
#include <cstdlib>

#include "factory.hpp"

static void expect(const char *what, bool ok) {
    if (ok) return;
    std::printf("FAIL c++ %s\n", what);
    std::exit(1);
}

template <typename F> static std::string error_of(F f) {
    try {
        f();
    } catch (const factory::Error &e) {
        return e.details();
    }
    return "";
}

int main(int argc, char **argv) {
    std::string folder = argc > 1 ? argv[1] : "tests/embed";
    factory::Program shop(folder + "/shop.fact");
    expect("result", shop.call("divide", R"({"a": 7, "b": 2})") == "3");
    expect("a result that looks like its end", shop.call("greet", R"({"name": ",\"stdout\":\""})") == R"("HELLO ,\"STDOUT\":\"!")");
    expect("fault", error_of([&] { shop.call("divide", R"({"a": 7, "b": 0})"); }).find("requires_failed") != std::string::npos);
    shop.host([](std::string_view function, std::string_view arguments) -> std::string {
        if (function != "price" || arguments.find("bolt") == arguments.npos) throw std::runtime_error("no such item");
        return "25";
    });
    expect("host", shop.call("total", R"({"lines": [{"sku": "bolt", "count": 4}]})") == R"({"Ok":100})");
    expect("host error", shop.call("total", R"({"lines": [{"sku": "x", "count": 4}]})") == R"({"Err":"no such item"})");
    factory::Program moved = std::move(shop);
    expect("moved", moved.call("total", R"({"lines": [{"sku": "bolt", "count": 1}]})") == R"({"Ok":25})");
    expect("options", moved.call("read", R"({"path": "money.fact"})", "{\"allow_read\": \"" + folder + "\"}").find("shout") != std::string::npos);
    auto text = factory::Program::from_text("m.fact", "import a from \"a.fact\";\n\nfn f() -> Int {\n    return a.one();\n}\n",
                                            R"({"a.fact": "fn one() -> Int { return 1; }"})");
    expect("modules", text.call("f") == "1");
    expect("errors", error_of([] { factory::Program::from_text("m.fact", "fn f() -> Int { return x; }"); }).find("UNKNOWN_NAME") != std::string::npos);
    std::puts("c++: all passed");
}
