package main

import (
	"bufio"
	"fmt"
	"os"
	"strconv"
)

const most = 999

func bottles(n int) string {
	switch n {
	case 0:
		return "no more bottles of beer"
	case 1:
		return "1 bottle of beer"
	}
	return fmt.Sprintf("%d bottles of beer", n)
}

func verse(n int) string {
	it := "one"
	if n == 1 {
		it = "it"
	}
	return fmt.Sprintf("%s on the wall, %s.\nTake %s down and pass it around, %s on the wall.\n", bottles(n), bottles(n), it, bottles(n-1))
}

func main() {
	start := 99
	if len(os.Args) > 1 {
		n, err := strconv.Atoi(os.Args[1])
		if err != nil {
			n = -1
		}
		start = n
	}
	if start < 0 || start > most {
		fmt.Fprintf(os.Stderr, "give a number from 0 to %d\n", most)
		os.Exit(2)
	}
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	for n := start; n > 0; n-- {
		fmt.Fprintln(out, verse(n))
	}
	fmt.Fprintln(out, "No more bottles of beer on the wall, no more bottles of beer.")
	fmt.Fprintf(out, "Go to the store and buy some more, %s on the wall.\n", bottles(start))
}
