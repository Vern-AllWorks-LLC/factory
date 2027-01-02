package main

import (
	"fmt"
	"os"
	"slices"
	"strconv"
)

func fib(n int) int {
	if n < 2 {
		return n
	}
	return fib(n-1) + fib(n-2)
}

func longestCollatz(limit int) int {
	best, most := 0, 0
	for start := 1; start < limit; start++ {
		n, length := start, 1
		for n != 1 {
			if n%2 == 0 {
				n /= 2
			} else {
				n = 3*n + 1
			}
			length++
		}
		if length > most {
			most, best = length, start
		}
	}
	return best
}

func countPrimes(limit int) int {
	composite := make([]bool, limit)
	count := 0
	for i := 2; i < limit; i++ {
		if composite[i] {
			continue
		}
		count++
		for multiple := i * i; multiple < limit; multiple += i {
			composite[multiple] = true
		}
	}
	return count
}

func distance(a, b []int) int {
	row := make([]int, len(b)+1)
	for j := range row {
		row[j] = j
	}
	for i := range a {
		left, corner := i+1, i
		for j := range b {
			above, cost := row[j+1], 1
			if a[i] == b[j] {
				cost = 0
			}
			row[j] = left
			left = min(left+1, above+1, corner+cost)
			corner = above
		}
		row[len(b)] = left
	}
	return row[len(b)]
}

func letters(n, step int) []int {
	var out []int
	for i := range n {
		out = append(out, i*step%26)
	}
	return out
}

func products(n int) int {
	var xs []float64
	for i := range n {
		xs = append(xs, float64(i%10))
	}
	total := 0.0
	for range 10 {
		for _, x := range xs {
			total += x * x
		}
	}
	return int(total)
}

func tally(n int) int {
	counts := map[int]int{}
	x, most := 1, 0
	for range n {
		x = x * 16807 % 2147483647
		counts[x%1000]++
	}
	for _, count := range counts {
		most = max(most, count)
	}
	return most
}

func distinctKeys(n int) int {
	last := map[int]int{}
	x := 1
	for i := range n {
		x = x * 16807 % 2147483647
		last[x] = i
	}
	return len(last)
}

func sort(n int) int {
	var xs []int
	x, sum := 1, 0
	for range n {
		x = x * 16807 % 2147483647
		xs = append(xs, x)
	}
	slices.Sort(xs)
	for _, y := range xs {
		sum = (sum*31 + y) % 1000003
	}
	return sum
}

func main() {
	n, _ := strconv.Atoi(os.Args[2])
	computations := map[string]func() int{
		"calls":    func() int { return fib(n) },
		"loop":     func() int { return longestCollatz(n) },
		"primes":   func() int { return countPrimes(n) },
		"distance": func() int { return distance(letters(n, 7), letters(n, 11)) },
		"products": func() int { return products(n) },
		"map":      func() int { return tally(n) },
		"keys":     func() int { return distinctKeys(n) },
		"sort":     func() int { return sort(n) },
	}
	fmt.Println(computations[os.Args[1]]())
}
