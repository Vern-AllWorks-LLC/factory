package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"strconv"
	"strings"
)

type task struct {
	Title string `json:"title"`
	Done  bool   `json:"done"`
}

const store = "todo.json"

func act(args []string) ([]task, error) {
	tasks := []task{}
	saved, err := os.ReadFile(store)
	if err == nil {
		err = json.Unmarshal(saved, &tasks)
	}
	if err != nil && !errors.Is(err, fs.ErrNotExist) {
		return nil, err
	}
	command := "list"
	if len(args) > 0 {
		command = args[0]
	}
	switch command {
	case "list":
		return tasks, nil
	case "add":
		title := strings.TrimSpace(strings.Join(args[1:], " "))
		if title == "" {
			return nil, errors.New("say what is to be done")
		}
		tasks = append(tasks, task{Title: title})
	case "done":
		number := ""
		if len(args) > 1 {
			number = args[1]
		}
		n, err := strconv.Atoi(number)
		if err != nil || n < 1 || n > len(tasks) {
			return nil, fmt.Errorf("no task has the number %s", number)
		}
		tasks[n-1].Done = true
	default:
		return nil, errors.New("use add, done or list")
	}
	var out bytes.Buffer
	encoder := json.NewEncoder(&out)
	encoder.SetEscapeHTML(false)
	if err := encoder.Encode(tasks); err != nil {
		return nil, err
	}
	return tasks, os.WriteFile(store, out.Bytes(), 0o644)
}

func main() {
	tasks, err := act(os.Args[1:])
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	for i, t := range tasks {
		mark := " "
		if t.Done {
			mark = "x"
		}
		fmt.Fprintf(out, "[%s] %d. %s\n", mark, i+1, t.Title)
	}
}
