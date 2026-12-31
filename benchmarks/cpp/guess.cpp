#include <iostream>
#include <random>
#include <sstream>
#include <string>

int main() {
    std::random_device system;
    const int number = std::uniform_int_distribution(1, 100)(system);
    std::cout << "I am thinking of a number from 1 to 100.\n";
    std::string line;
    for (int tries = 0; tries < 10 && std::getline(std::cin, line);) {
        std::istringstream words(line);
        long long guess;
        if (!(words >> guess) || !(words >> std::ws).eof()) {
            std::cout << "That is not a number.\n";
            continue;
        }
        tries++;
        if (guess == number) {
            std::cout << "Right, after " << tries << "!\n";
            return 0;
        }
        std::cout << (guess < number ? "Too low.\n" : "Too high.\n");
        if (tries == 10) std::cout << "It was " << number << ".\n";
    }
    return 1;
}
