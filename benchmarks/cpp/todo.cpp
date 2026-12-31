#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

struct Task {
    std::string title;
    bool done = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Task, title, done)

const std::filesystem::path store = "todo.json";

std::string trim(const std::string &text) {
    const char *space = " \t\r\n";
    const auto from = text.find_first_not_of(space);
    return from == std::string::npos ? "" : text.substr(from, text.find_last_not_of(space) - from + 1);
}

std::vector<Task> act(const std::vector<std::string> &args) {
    std::vector<Task> tasks;
    if (std::filesystem::exists(store)) tasks = nlohmann::json::parse(std::ifstream(store)).get<std::vector<Task>>();
    const std::string command = args.empty() ? "list" : args[0];
    if (command == "list") return tasks;
    if (command == "add") {
        std::string title;
        for (std::size_t i = 1; i < args.size(); i++) title += (i > 1 ? " " : "") + args[i];
        title = trim(title);
        if (title.empty()) throw std::runtime_error("say what is to be done");
        tasks.push_back({title});
    } else if (command == "done") {
        const std::string number = args.size() > 1 ? args[1] : "";
        std::size_t n = 0;
        auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), n);
        if (error != std::errc{} || end != number.data() + number.size() || n < 1 || n > tasks.size())
            throw std::runtime_error("no task has the number " + number);
        tasks[n - 1].done = true;
    } else {
        throw std::runtime_error("use add, done or list");
    }
    std::vector<nlohmann::ordered_json> saved; // keeps the order of the fields
    for (const Task &task : tasks) saved.push_back({{"title", task.title}, {"done", task.done}});
    std::ofstream out(store);
    out << nlohmann::ordered_json(saved).dump() << '\n';
    if (!out.flush()) throw std::runtime_error("cannot write " + store.string());
    return tasks;
}

int main(int argc, char **argv) {
    try {
        int number = 0;
        for (const Task &task : act({argv + 1, argv + argc})) std::cout << '[' << (task.done ? 'x' : ' ') << "] " << ++number << ". " << task.title << '\n';
    } catch (const std::exception &problem) {
        std::cerr << problem.what() << '\n';
        return 1;
    }
}
