// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
package factory

import (
	"encoding/json"
	"errors"
	"strings"
	"sync"
	"testing"
)

const folder = "../../tests/embed"

type line struct {
	Sku   string `json:"sku"`
	Count int    `json:"count"`
}

func kind(err error) string {
	var e *Error
	if errors.As(err, &e) {
		return e.Kind
	}
	return ""
}

func TestShop(t *testing.T) {
	shop, err := Load(folder + "/shop.fact")
	if err != nil {
		t.Fatal(err)
	}
	var n int
	if err := shop.Call("divide", map[string]int{"a": 7, "b": 2}, nil, &n); err != nil || n != 3 {
		t.Fatal(n, err)
	}
	if err := shop.Call("divide", map[string]int{"a": 7, "b": 0}, nil, &n); kind(err) != "requires_failed" {
		t.Fatal(err)
	}
	if err := shop.Call("total", map[string]any{"lines": []line{}}, nil, nil); kind(err) != "not_granted" {
		t.Fatal(err)
	}
	a, err := shop.Run("greet", map[string]string{"name": "🙂"}, nil)
	if err != nil || a.Stdout != "greeting 🙂\n" || string(a.Result) != `"HELLO 🙂!"` {
		t.Fatal(a, err)
	}
	shop.Host = map[string]HostFunc{"price": func(arguments json.RawMessage) (any, error) {
		var a line
		if err := json.Unmarshal(arguments, &a); err != nil {
			return nil, err
		}
		if a.Sku == "panic" {
			panic("oh no")
		}
		if a.Sku != "bolt" {
			return nil, errors.New("no such item")
		}
		return 25, nil
	}}
	total := func(sku string, count int) (int, error) {
		var r Result[int]
		if err := shop.Call("total", map[string]any{"lines": []line{{sku, count}}}, nil, &r); err != nil {
			return 0, err
		}
		return r.Get()
	}
	if n, err := total("bolt", 4); n != 100 || err != nil {
		t.Fatal(n, err)
	}
	for sku, want := range map[string]string{"gold": "no such item", "panic": "oh no"} {
		if _, err := total(sku, 1); err == nil || err.Error() != want {
			t.Fatal(sku, err)
		}
	}
	var text Result[string]
	if err := shop.Call("read", map[string]string{"path": "money.fact"}, &Options{AllowRead: folder}, &text); err != nil || !strings.Contains(*text.Ok, "shout") {
		t.Fatal(text, err)
	}
	var wait sync.WaitGroup
	for i := 0; i < 16; i++ {
		wait.Add(1)
		go func(i int) {
			defer wait.Done()
			for k := 0; k < 10; k++ {
				if n, err := total("bolt", i); n != 25*i || err != nil {
					t.Error(n, err)
				}
			}
		}(i)
	}
	wait.Wait()
}

func TestText(t *testing.T) {
	p, err := LoadText("m.fact", `import a from "a.fact"; fn f() -> Int { return a.one(); }`, map[string]string{"a.fact": "fn one() -> Int { return 1; }"})
	if err != nil {
		t.Fatal(err)
	}
	var n int
	if err := p.Call("f", nil, nil, &n); err != nil || n != 1 {
		t.Fatal(n, err)
	}
	if _, err := LoadText("m.fact", "fn f() -> Int { return x; }", nil); err == nil || !strings.Contains(err.Error(), "UNKNOWN_NAME") {
		t.Fatal(err)
	}
}
