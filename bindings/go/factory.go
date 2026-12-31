// Package factory runs programs written in Factory, a language for code that
// AI agents write.
//
//	shop, err := factory.Load("shop.fact")
//	shop.Host = map[string]factory.HostFunc{"price": func(arguments json.RawMessage) (any, error) { return 25, nil }}
//	var total factory.Result[int]
//	err = shop.Call("total", map[string]any{"lines": lines}, nil, &total)
//
// The C sources are compiled along with it, so all it needs is a C compiler.
//
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
package factory

/*
#cgo CFLAGS: -std=c11 -D_XOPEN_SOURCE=700 -O2
#cgo linux LDFLAGS: -lm -ldl -lpthread
#cgo darwin LDFLAGS: -lm
#cgo windows LDFLAGS: -lm -lbcrypt -lwinhttp -lpthread
#include <stdint.h>
#include <stdlib.h>
#include "../../src/factory.h"

extern void factoryGoAnswer(uintptr_t, char *, char *, factory_reply *);

static void answer(void *context, const char *function, const char *arguments, factory_reply *reply) {
    factoryGoAnswer((uintptr_t)context, (char *)function, (char *)arguments, reply);
}

static char *call(factory_program *p, const char *f, const char *a, const char *o, uintptr_t host) {
    return factory_call_with(p, f, a, o, host ? answer : NULL, (void *)host);
}
*/
import "C"

import (
	"encoding/json"
	"errors"
	"fmt"
	"runtime"
	"runtime/cgo"
	"strings"
	"unsafe"
)

// HostFunc provides a foreign function. It gets a JSON object of the
// arguments; its result is encoded as JSON, and an error becomes an Err.
type HostFunc func(arguments json.RawMessage) (any, error)

// Program is a loaded program. It can be used from several goroutines, as long
// as Host is not changed meanwhile.
type Program struct {
	p *C.factory_program
	// Host has the foreign functions of the program by name.
	Host map[string]HostFunc
}

// Options grant authority to one call and limit it. Zero values grant nothing.
type Options struct {
	AllowRead   string   `json:"allow_read,omitempty"`
	AllowWrite  string   `json:"allow_write,omitempty"`
	AllowEnv    []string `json:"allow_env,omitempty"`
	AllowNet    []string `json:"allow_net,omitempty"`
	AllowRun    []string `json:"allow_run,omitempty"`
	AllowClock  bool     `json:"allow_clock,omitempty"`
	AllowRandom bool     `json:"allow_random,omitempty"`
	MaxSteps    uint64   `json:"max_steps,omitempty"`
	MaxMemory   uint64   `json:"max_memory,omitempty"` // megabytes
	MaxTime     uint64   `json:"max_time,omitempty"`   // milliseconds
	Seed        *uint64  `json:"seed,omitempty"`
	Input       string   `json:"input,omitempty"`
	Record      string   `json:"record,omitempty"`
	Replay      string   `json:"replay,omitempty"`
}

// Result is a Factory Result with Text errors.
type Result[T any] struct {
	Ok  *T      `json:"Ok"`
	Err *string `json:"Err"`
}

// Get returns the value, or the Err as an error.
func (r Result[T]) Get() (T, error) {
	var zero T
	if r.Err != nil {
		return zero, errors.New(*r.Err)
	}
	if r.Ok == nil {
		return zero, errors.New("the result is empty")
	}
	return *r.Ok, nil
}

// Error is a program with errors, a fault, or a call that was refused.
type Error struct {
	Kind    string // such as "requires_failed" or "not_granted"
	Message string
	Details json.RawMessage // the whole answer, or the diagnostics
}

func (e *Error) Error() string { return e.Kind + ": " + e.Message }

// Answer is everything a call gives.
type Answer struct {
	Result  json.RawMessage
	Stdout  string
	Stderr  string
	Effects uint64
	Steps   uint64
}

func cstring(s string) (*C.char, error) {
	if strings.IndexByte(s, 0) >= 0 {
		return nil, errors.New("the text contains U+0000")
	}
	return C.CString(s), nil
}

func wrap(p *C.factory_program) (*Program, error) {
	if C.factory_ok(p) == 0 {
		details := C.GoString(C.factory_diagnostics(p))
		C.factory_unload(p)
		return nil, &Error{"program_errors", details, json.RawMessage(details)}
	}
	r := &Program{p: p}
	runtime.SetFinalizer(r, func(r *Program) { C.factory_unload(r.p) })
	return r, nil
}

// Load reads a program from a file.
func Load(path string) (*Program, error) {
	c, err := cstring(path)
	if err != nil {
		return nil, err
	}
	defer C.free(unsafe.Pointer(c))
	return wrap(C.factory_load_file(c))
}

// LoadText takes a program from text. Modules maps import paths to texts.
func LoadText(name, text string, modules map[string]string) (*Program, error) {
	if modules == nil {
		modules = map[string]string{}
	}
	m, err := json.Marshal(modules)
	if err != nil {
		return nil, err
	}
	var c [3]*C.char
	for i, s := range []string{name, text, string(m)} {
		if c[i], err = cstring(s); err != nil {
			return nil, err
		}
		defer C.free(unsafe.Pointer(c[i]))
	}
	return wrap(C.factory_load_text(c[0], c[1], c[2]))
}

//export factoryGoAnswer
func factoryGoAnswer(handle C.uintptr_t, function, arguments *C.char, reply *C.factory_reply) {
	fail := func(message string) {
		c := C.CString(strings.ReplaceAll(message, "\x00", " "))
		defer C.free(unsafe.Pointer(c))
		C.factory_reply_error(reply, c)
	}
	defer func() {
		if r := recover(); r != nil {
			fail(fmt.Sprint(r))
		}
	}()
	host := cgo.Handle(handle).Value().(map[string]HostFunc)
	f, ok := host[C.GoString(function)]
	if !ok {
		fail("the host has no function `" + C.GoString(function) + "`")
		return
	}
	v, err := f(json.RawMessage(C.GoString(arguments)))
	if err != nil {
		fail(err.Error())
		return
	}
	b, err := json.Marshal(v)
	if err != nil {
		fail(err.Error())
		return
	}
	c := C.CString(string(b))
	defer C.free(unsafe.Pointer(c))
	C.factory_reply_ok(reply, c)
}

// Run calls a function. Arguments are encoded as a JSON object; nil has none.
func (p *Program) Run(function string, arguments any, options *Options) (*Answer, error) {
	if arguments == nil {
		arguments = struct{}{}
	}
	if options == nil {
		options = &Options{}
	}
	a, err := json.Marshal(arguments)
	if err != nil {
		return nil, err
	}
	o, err := json.Marshal(options)
	if err != nil {
		return nil, err
	}
	var c [3]*C.char
	for i, s := range []string{function, string(a), string(o)} {
		if c[i], err = cstring(s); err != nil {
			return nil, err
		}
		defer C.free(unsafe.Pointer(c[i]))
	}
	var host C.uintptr_t
	if len(p.Host) > 0 {
		h := cgo.NewHandle(p.Host)
		defer h.Delete()
		host = C.uintptr_t(h)
	}
	r := C.call(p.p, c[0], c[1], c[2], host)
	runtime.KeepAlive(p)
	text := []byte(C.GoString(r))
	C.factory_free(r)
	var answer struct {
		Answer
		Ok           bool
		Fault, Error *struct{ Kind, Message string }
	}
	if err := json.Unmarshal(text, &answer); err != nil {
		return nil, err
	}
	for _, e := range []*struct{ Kind, Message string }{answer.Fault, answer.Error} {
		if e != nil {
			return nil, &Error{e.Kind, e.Message, text}
		}
	}
	return &answer.Answer, nil
}

// Call calls a function and decodes its result into out, unless that is nil.
func (p *Program) Call(function string, arguments any, options *Options, out any) error {
	answer, err := p.Run(function, arguments, options)
	if err != nil || out == nil {
		return err
	}
	return json.Unmarshal(answer.Result, out)
}

// Schema returns the JSON Schemas of the functions that can be called.
func (p *Program) Schema() json.RawMessage {
	defer runtime.KeepAlive(p)
	return json.RawMessage(C.GoString(C.factory_schema(p.p)))
}

// Version is the version of the language.
func Version() string { return C.GoString(C.factory_version()) }
