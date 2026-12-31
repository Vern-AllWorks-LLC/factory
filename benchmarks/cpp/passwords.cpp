#include <charconv>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <string_view>

constexpr std::string_view letters = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";

int main(int argc, char **argv) {
    int size = 20;
    if (argc > 1) {
        const char *end = argv[1] + std::strlen(argv[1]);
        if (auto [stop, error] = std::from_chars(argv[1], end, size); error != std::errc{} || stop != end) size = 0;
    }
    if (size < 12 || size > 128) {
        std::cerr << "give a length from 12 to 128\n";
        return 2;
    }
    std::random_device system; // the random numbers of the system
    std::uniform_int_distribution<std::size_t> pick(0, letters.size() - 1);
    std::string password;
    for (int i = 0; i < size; i++) password += letters[pick(system)];
    std::cout << password << '\n';
}
