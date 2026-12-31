package main

import (
	"crypto/rand"
	"fmt"
	"math/big"
	"os"
	"strconv"
)

const letters = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789"

func main() {
	size := 20
	if len(os.Args) > 1 {
		size, _ = strconv.Atoi(os.Args[1])
	}
	if size < 12 || size > 128 {
		fmt.Fprintln(os.Stderr, "give a length from 12 to 128")
		os.Exit(2)
	}
	password := make([]byte, size)
	for i := range password {
		n, err := rand.Int(rand.Reader, big.NewInt(int64(len(letters))))
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		password[i] = letters[n.Int64()]
	}
	fmt.Println(string(password))
}
