package main

import (
	"context"
	"fmt"
	"html"
	"io"
	"net/http"
	"os"
	"strings"
	"sync"
	"time"
)

const patience = 10 * time.Second

var client = http.Client{
	Timeout:       patience,
	CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
}

func fetch(ctx context.Context, method, url string) (int, string, error) {
	request, err := http.NewRequestWithContext(ctx, method, url, nil)
	if err != nil {
		return 0, "", err
	}
	reply, err := client.Do(request)
	if err != nil {
		return 0, "", err
	}
	defer reply.Body.Close()
	body, err := io.ReadAll(reply.Body)
	return reply.StatusCode, string(body), err
}

func links(page, host string) []string {
	var found []string
	seen := map[string]bool{}
	for _, piece := range strings.Split(page, `href="`)[1:] {
		target, _, _ := strings.Cut(piece, `"`)
		url, _, _ := strings.Cut(html.UnescapeString(target), "#")
		if strings.HasPrefix(url, "/") && !strings.HasPrefix(url, "//") {
			url = host + url
		}
		if strings.HasPrefix(url, host+"/") && !seen[url] {
			seen[url] = true
			found = append(found, url)
		}
	}
	return found
}

func judge(ctx context.Context, url string) string {
	status, _, err := fetch(ctx, "HEAD", url)
	switch {
	case ctx.Err() != nil:
		return "no answer in time"
	case err != nil:
		return err.Error()
	case status < 400:
		return "ok"
	}
	return fmt.Sprintf("status %d", status)
}

func main() {
	page := ""
	if len(os.Args) > 1 {
		page = os.Args[1]
	}
	_, body, err := fetch(context.Background(), "GET", page)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	parts := strings.Split(page, "/")
	found := links(body, strings.Join(parts[:min(3, len(parts))], "/"))
	verdicts := make([]string, len(found))
	ctx, cancel := context.WithTimeout(context.Background(), 6*patience)
	defer cancel()
	var wait sync.WaitGroup
	slots := make(chan struct{}, 8)
	for i, url := range found {
		wait.Add(1)
		slots <- struct{}{}
		go func(i int, url string) {
			defer func() { <-slots; wait.Done() }()
			verdicts[i] = judge(ctx, url)
		}(i, url)
	}
	wait.Wait()
	broken := 0
	for i, url := range found {
		fmt.Printf("%s  %s\n", verdicts[i], url)
		if verdicts[i] != "ok" {
			broken++
		}
	}
	fmt.Printf("%d links, %d broken\n", len(found), broken)
	os.Exit(min(broken, 1))
}
