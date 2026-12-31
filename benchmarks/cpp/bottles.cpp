#include <charconv>
#include <format>
#include <iostream>
#include <string>
#include <string_view>

constexpr int most = 999;

std::string bottles(int n) {
    if (n == 0) return "no more bottles of beer";
    return n == 1 ? "1 bottle of beer" : std::format("{} bottles of beer", n);
}

std::string verse(int n) {
    return std::format("{0} on the wall, {0}.\nTake {1} down and pass it around, {2} on the wall.\n", bottles(n), n == 1 ? "it" : "one", bottles(n - 1));
}

int main(int argc, char **argv) {
    int start = 99;
    if (argc > 1) {
        std::string_view text = argv[1];
        auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), start);
        if (error != std::errc{} || end != text.data() + text.size()) start = -1;
    }
    if (start < 0 || start > most) {
        std::cerr << "give a number from 0 to " << most << '\n';
        return 2;
    }
    for (int n = start; n > 0; n--) std::cout << verse(n) << '\n';
    std::cout << "No more bottles of beer on the wall, no more bottles of beer.\n"
              << "Go to the store and buy some more, " << bottles(start) << " on the wall.\n";
}
