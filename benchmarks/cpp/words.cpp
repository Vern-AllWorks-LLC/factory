#include <algorithm>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "utf8.hpp"

std::string read_file(const std::string &name) {
    std::ifstream file(name, std::ios::binary);
    if (!file) throw std::runtime_error("cannot read " + name);
    std::string text{std::istreambuf_iterator<char>(file), {}};
    if (!valid_utf8(text)) throw std::runtime_error(name + " is not UTF-8");
    return text;
}

// Letters and apostrophes. In UTF-8, the characters from U+00C0 start with a
// byte from 0xC3, and those from U+0080 to U+00BF with 0xC2.
std::size_t letter(const std::string &text, std::size_t i) {
    const auto byte = static_cast<unsigned char>(text[i]);
    if ((byte >= 'a' && byte <= 'z') || byte == '\'') return 1;
    return byte < 0xC3 ? 0 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
}

int main(int argc, char **argv) {
    std::vector<std::future<std::string>> pages;
    for (int i = 1; i < argc; i++) pages.push_back(std::async(std::launch::async, read_file, std::string(argv[i])));
    std::unordered_map<std::string, long> counts;
    int status = 0;
    for (auto &page : pages) {
        std::string text;
        try {
            text = page.get();
        } catch (const std::exception &problem) {
            std::cerr << problem.what() << '\n';
            status = 1;
            continue;
        }
        for (char &c : text)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        for (std::size_t i = 0; i < text.size();) {
            const std::size_t start = i;
            while (i < text.size() && letter(text, i)) i += letter(text, i);
            if (i > start) counts[text.substr(start, i - start)]++;
            else i++;
        }
    }
    std::vector<std::pair<std::string, long>> top(counts.begin(), counts.end());
    std::ranges::sort(top, [](const auto &a, const auto &b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    for (std::size_t i = 0; i < std::min<std::size_t>(top.size(), 10); i++) std::cout << top[i].second << ' ' << top[i].first << '\n';
    return status;
}
