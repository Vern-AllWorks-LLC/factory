package main

import (
	"errors"
	"fmt"
	"os"
	"strings"
	"unicode/utf8"
)

var escaper = strings.NewReplacer("&", "&amp;", "<", "&lt;", ">", "&gt;", `"`, "&quot;", "'", "&#39;")

func body(notes string) string {
	var out strings.Builder
	inList := false
	for _, block := range strings.Split(notes, "\n") {
		line := strings.TrimSpace(block)
		item, isItem := strings.CutPrefix(line, "- ")
		if isItem != inList {
			inList = isItem
			if inList {
				out.WriteString("<ul>\n")
			} else {
				out.WriteString("</ul>\n")
			}
		}
		if isItem {
			fmt.Fprintf(&out, "<li>%s</li>\n", escaper.Replace(strings.TrimSpace(item)))
		} else if heading, ok := strings.CutPrefix(line, "# "); ok {
			fmt.Fprintf(&out, "<h1>%s</h1>\n", escaper.Replace(strings.TrimSpace(heading)))
		} else if line != "" {
			fmt.Fprintf(&out, "<p>%s</p>\n", escaper.Replace(line))
		}
	}
	if inList {
		out.WriteString("</ul>\n")
	}
	return out.String()
}

func convert(from, to string) error {
	notes, err := os.ReadFile(from)
	if err != nil {
		return err
	}
	if !utf8.Valid(notes) {
		return errors.New("the file is not UTF-8")
	}
	page := "<!DOCTYPE html>\n<html lang=\"en\">\n<meta charset=\"utf-8\">\n<title>" + escaper.Replace(from) + "</title>\n" + body(string(notes)) + "</html>\n"
	return os.WriteFile(to, []byte(page), 0o644)
}

func main() {
	if len(os.Args) != 3 {
		fmt.Fprintln(os.Stderr, "give a text file and the page to write")
		os.Exit(2)
	}
	if err := convert(os.Args[1], os.Args[2]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
