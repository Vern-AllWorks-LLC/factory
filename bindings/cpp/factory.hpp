// Factory for C++17. Header only: link with libfactory.
//
//     factory::Program shop("shop.fact");
//     shop.host([](std::string_view name, std::string_view arguments) { return "25"; });
//     std::string cents = shop.call("total", R"({"lines": []})");
//
// Arguments, options and results are JSON text; see src/factory.h.
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
#ifndef FACTORY_HPP
#define FACTORY_HPP

#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "factory.h"

namespace factory {

/// The program did not load, a function faulted, or a call was refused.
class Error : public std::runtime_error {
public:
    Error(const std::string &message, std::string details) : std::runtime_error(message), details_(std::move(details)) {}
    /// The whole answer, or the diagnostics of a program, as JSON.
    const std::string &details() const noexcept { return details_; }

private:
    std::string details_;
};

/// Answers a foreign function with JSON. Anything thrown becomes an Err.
using Host = std::function<std::string(std::string_view function, std::string_view arguments)>;

class Program {
public:
    explicit Program(const std::string &path) : p_(factory_load_file(path.c_str())) { require_ok(); }
    /// Load from text. `modules` is a JSON object from import paths to texts.
    static Program from_text(const std::string &name, const std::string &text, const std::string &modules = "{}") {
        return Program(factory_load_text(name.c_str(), text.c_str(), modules.c_str()));
    }

    /// Provide the foreign functions of the program.
    void host(Host h) {
        host_ = std::make_unique<Host>(std::move(h));
        factory_set_host(p_.get(), &Program::answer, host_.get());
    }

    /// The result as JSON. Throws Error on a fault.
    std::string call(const std::string &function, const std::string &arguments = "{}", const std::string &options = "{}") const {
        std::string text = call_raw(function, arguments, options);
        constexpr std::string_view good = "{\"ok\":true,\"result\":";
        if (text.compare(0, good.size(), good) != 0) throw Error("`" + function + "` failed: " + text, text);
        // Text inside the result has its quotes escaped, so this can only be the end of it.
        return text.substr(good.size(), text.find(",\"stdout\":\"", good.size()) - good.size());
    }
    /// The whole answer: also output, steps, and faults.
    std::string call_raw(const std::string &function, const std::string &arguments = "{}", const std::string &options = "{}") const {
        std::unique_ptr<char, void (*)(char *)> r(factory_call(p_.get(), function.c_str(), arguments.c_str(), options.c_str()), factory_free);
        return r.get();
    }
    std::string schema() const { return factory_schema(p_.get()); }
    std::string diagnostics() const { return factory_diagnostics(p_.get()); }

private:
    struct Unload {
        void operator()(factory_program *p) const { factory_unload(p); }
    };
    explicit Program(factory_program *p) : p_(p) { require_ok(); }
    void require_ok() const {
        if (!factory_ok(p_.get())) throw Error("the program has errors: " + diagnostics(), diagnostics());
    }
    static void answer(void *context, const char *function, const char *arguments, factory_reply *reply) {
        try {
            factory_reply_ok(reply, (*static_cast<Host *>(context))(function, arguments).c_str());
        } catch (const std::exception &e) {
            factory_reply_error(reply, e.what());
        } catch (...) {
            factory_reply_error(reply, "the host threw something that is not an exception");
        }
    }

    std::unique_ptr<factory_program, Unload> p_;
    std::unique_ptr<Host> host_;
};

inline std::string version() { return factory_version(); }

} // namespace factory

#endif
