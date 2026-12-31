#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "http.hpp"

constexpr long patience = 10;
using Clock = std::chrono::steady_clock;

std::vector<std::string> links(const std::string &page, const std::string &host) {
    const std::string mark = "href=\"";
    std::vector<std::string> found;
    for (auto at = page.find(mark); at != std::string::npos; at = page.find(mark, at + 1)) {
        const auto from = at + mark.size();
        std::string url = unescape(page.substr(from, page.find('"', from) - from));
        url = url.substr(0, url.find('#'));
        if (url.starts_with("/") && !url.starts_with("//")) url = host + url;
        if (url.starts_with(host + "/") && std::ranges::find(found, url) == found.end()) found.push_back(url);
    }
    return found;
}

std::string judge(const std::string &url, Clock::time_point deadline) {
    if (Clock::now() > deadline) return "no answer in time";
    try {
        const long status = fetch(url, patience, true).status;
        return status < 400 ? "ok" : std::format("status {}", status);
    } catch (const std::exception &problem) {
        return problem.what();
    }
}

int main(int argc, char **argv) {
    const std::string page = argc > 1 ? argv[1] : "";
    Curl curl;
    std::string body;
    try {
        body = fetch(page, patience).body;
    } catch (const std::exception &problem) {
        std::cerr << problem.what() << '\n';
        return 2;
    }
    const auto scheme = page.find("//");
    const auto found = links(body, page.substr(0, page.find('/', scheme == std::string::npos ? 0 : scheme + 2)));
    const auto deadline = Clock::now() + std::chrono::seconds(patience * 6);
    std::vector<std::string> verdicts(found.size());
    std::atomic<std::size_t> next = 0;
    {
        std::vector<std::jthread> workers;
        for (std::size_t w = 0; w < std::min<std::size_t>(found.size(), 8); w++)
            workers.emplace_back([&] {
                for (std::size_t i; (i = next++) < found.size();) verdicts[i] = judge(found[i], deadline);
            });
    }
    for (std::size_t i = 0; i < found.size(); i++) std::cout << verdicts[i] << "  " << found[i] << '\n';
    const auto broken = std::ranges::count_if(verdicts, [](const std::string &v) { return v != "ok"; });
    std::cout << found.size() << " links, " << broken << " broken\n";
    return broken > 0;
}
