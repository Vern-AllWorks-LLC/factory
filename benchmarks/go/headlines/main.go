package main

import (
	"fmt"
	"html"
	"io"
	"net/http"
	"os"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
)

type story struct{ title, link string }

var sources = []struct{ name, url string }{
	{"NPR News", "https://feeds.npr.org/1001/rss.xml"},
	{"NPR National", "https://feeds.npr.org/1003/rss.xml"},
	{"PBS NewsHour", "https://www.pbs.org/newshour/feeds/rss/headlines"},
}

var client = http.Client{Timeout: 15 * time.Second}

func between(text, open, end string) (string, bool) {
	_, rest, found := strings.Cut(text, open)
	inside, _, closed := strings.Cut(rest, end)
	return inside, found && closed
}

func content(xml, name string) string {
	inside, ok := between(xml, "<"+name+">", "</"+name+">")
	if !ok {
		return ""
	}
	text, raw := between(inside, "<![CDATA[", "]]>")
	if !raw {
		text = html.UnescapeString(strings.TrimSpace(inside))
	}
	// Control characters can do more in a terminal than show.
	return strings.TrimSpace(strings.Map(func(c rune) rune {
		if unicode.IsControl(c) {
			return ' '
		}
		return c
	}, text))
}

func gather(url string) ([]story, error) {
	reply, err := client.Get(url)
	if err != nil {
		return nil, err
	}
	defer reply.Body.Close()
	if reply.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("status %d", reply.StatusCode)
	}
	xml, err := io.ReadAll(reply.Body)
	if err != nil {
		return nil, err
	}
	var stories []story
	for _, piece := range strings.Split(string(xml), "<item>")[1:] {
		item, _, closed := strings.Cut(piece, "</item>")
		if title := content(item, "title"); closed && title != "" {
			stories = append(stories, story{title, content(item, "link")})
		}
	}
	return stories, nil
}

func main() {
	count := 5
	if len(os.Args) > 1 {
		count, _ = strconv.Atoi(os.Args[1])
	}
	if count < 1 {
		fmt.Fprintln(os.Stderr, "give the number of headlines, such as 5")
		os.Exit(2)
	}
	pages, errs := make([][]story, len(sources)), make([]error, len(sources))
	var wait sync.WaitGroup
	for i := range sources {
		wait.Add(1)
		go func(i int) {
			defer wait.Done()
			pages[i], errs[i] = gather(sources[i].url)
		}(i)
	}
	wait.Wait()
	seen, failures := map[string]bool{}, 0
	for i, source := range sources {
		fmt.Println(source.name)
		if errs[i] != nil {
			fmt.Fprintln(os.Stderr, " ", errs[i])
			failures++
			continue
		}
		shown := 0
		for _, s := range pages[i] {
			if shown < count && !seen[s.title] {
				fmt.Printf("  %s\n    %s\n", s.title, s.link)
				seen[s.title] = true
				shown++
			}
		}
	}
	if failures == len(sources) {
		os.Exit(1)
	}
}
