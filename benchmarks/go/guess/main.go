package main

import (
	"bufio"
	"crypto/rand"
	"fmt"
	"math/big"
	"os"
	"strconv"
	"strings"
)

func main() {
	picked, err := rand.Int(rand.Reader, big.NewInt(100))
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	number := int(picked.Int64()) + 1
	fmt.Println("I am thinking of a number from 1 to 100.")
	lines := bufio.NewScanner(os.Stdin)
	for tries := 0; tries < 10 && lines.Scan(); {
		guess, err := strconv.Atoi(strings.TrimSpace(lines.Text()))
		if err != nil {
			fmt.Println("That is not a number.")
			continue
		}
		tries++
		switch {
		case guess < number:
			fmt.Println("Too low.")
		case guess > number:
			fmt.Println("Too high.")
		default:
			fmt.Printf("Right, after %d!\n", tries)
			return
		}
		if tries == 10 {
			fmt.Printf("It was %d.\n", number)
		}
	}
	os.Exit(1)
}
