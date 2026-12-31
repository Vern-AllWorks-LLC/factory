package main

import (
	"fmt"
	"os"
	"sort"
	"strings"
	"sync"
	"unicode/utf8"
)

func isSeparator(c rune) bool {
	return !(c >= 'a' && c <= 'z' || c == '\'' || c > 0xbf)
}

func lower(c rune) rune {
	if c >= 'A' && c <= 'Z' {
		return c + 'a' - 'A'
	}
	return c
}

func read(name string) (string, error) {
	data, err := os.ReadFile(name)
	if err == nil && !utf8.Valid(data) {
		err = fmt.Errorf("%s: not UTF-8", name)
	}
	return string(data), err
}

func main() {
	names := os.Args[1:]
	pages, errs := make([]string, len(names)), make([]error, len(names))
	var wait sync.WaitGroup
	for i, name := range names {
		wait.Add(1)
		go func(i int, name string) {
			defer wait.Done()
			pages[i], errs[i] = read(name)
		}(i, name)
	}
	wait.Wait()
	counts, status := map[string]int{}, 0
	for i, page := range pages {
		if errs[i] != nil {
			fmt.Fprintln(os.Stderr, errs[i])
			status = 1
			continue
		}
		for _, word := range strings.FieldsFunc(strings.Map(lower, page), isSeparator) {
			counts[word]++
		}
	}
	words := make([]string, 0, len(counts))
	for word := range counts {
		words = append(words, word)
	}
	sort.Slice(words, func(i, j int) bool {
		a, b := words[i], words[j]
		return counts[a] > counts[b] || counts[a] == counts[b] && a < b
	})
	for i := 0; i < len(words) && i < 10; i++ {
		fmt.Println(counts[words[i]], words[i])
	}
	os.Exit(status)
}
