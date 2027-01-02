#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

using std::vector;

int64_t fib(int64_t n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int64_t longest_collatz(int64_t limit) {
    int64_t best = 0, most = 0;
    for (int64_t start = 1; start < limit; start++) {
        int64_t n = start, length = 1;
        while (n != 1) {
            n = n % 2 == 0 ? n / 2 : 3 * n + 1;
            length++;
        }
        if (length > most) most = length, best = start;
    }
    return best;
}

int64_t count_primes(size_t limit) {
    vector<char> composite(limit, false);
    int64_t count = 0;
    for (size_t i = 2; i < limit; i++) {
        if (composite[i]) continue;
        count++;
        for (size_t multiple = i * i; multiple < limit; multiple += i) composite[multiple] = true;
    }
    return count;
}

int64_t distance(const vector<int64_t> &a, const vector<int64_t> &b) {
    vector<int64_t> row(b.size() + 1);
    for (size_t j = 0; j < row.size(); j++) row[j] = j;
    for (size_t i = 0; i < a.size(); i++) {
        int64_t left = i + 1, corner = i;
        for (size_t j = 0; j < b.size(); j++) {
            int64_t above = row[j + 1], cost = a[i] == b[j] ? 0 : 1;
            row[j] = left;
            left = std::min(std::min(left, above) + 1, corner + cost);
            corner = above;
        }
        row[b.size()] = left;
    }
    return row[b.size()];
}

vector<int64_t> letters(int64_t n, int64_t step) {
    vector<int64_t> out;
    for (int64_t i = 0; i < n; i++) out.push_back(i * step % 26);
    return out;
}

int64_t products(int64_t n) {
    vector<double> xs;
    for (int64_t i = 0; i < n; i++) xs.push_back(i % 10);
    double total = 0;
    for (int k = 0; k < 10; k++)
        for (double x : xs) total += x * x;
    return total;
}

int64_t tally(int64_t n) {
    std::unordered_map<int64_t, int64_t> counts;
    int64_t x = 1, most = 0;
    for (int64_t i = 0; i < n; i++) {
        x = x * 16807 % 2147483647;
        counts[x % 1000]++;
    }
    for (const auto &[key, count] : counts) most = std::max(most, count);
    return most;
}

int64_t distinct_keys(int64_t n) {
    std::unordered_map<int64_t, int64_t> last;
    int64_t x = 1;
    for (int64_t i = 0; i < n; i++) {
        x = x * 16807 % 2147483647;
        last[x] = i;
    }
    return last.size();
}

int64_t sort(int64_t n) {
    vector<int64_t> xs;
    int64_t x = 1, sum = 0;
    for (int64_t i = 0; i < n; i++) {
        x = x * 16807 % 2147483647;
        xs.push_back(x);
    }
    std::sort(xs.begin(), xs.end());
    for (int64_t y : xs) sum = (sum * 31 + y) % 1000003;
    return sum;
}

int main(int argc, char **argv) {
    std::string name = argv[1];
    int64_t n = std::stoll(argv[2]);
    std::cout << (name == "calls"      ? fib(n)
                  : name == "loop"     ? longest_collatz(n)
                  : name == "primes"   ? count_primes(n)
                  : name == "distance" ? distance(letters(n, 7), letters(n, 11))
                  : name == "products" ? products(n)
                  : name == "map"      ? tally(n)
                  : name == "keys"     ? distinct_keys(n)
                                       : sort(n))
              << "\n";
}
