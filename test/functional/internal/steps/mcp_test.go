// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

package steps

import (
	"strings"
	"testing"

	"github.com/lorenzocaprari/nesso/test/functional/internal/runner"
	"github.com/lorenzocaprari/nesso/test/functional/internal/scenario"
)

const matchRow = `{\"schema_version\":2,\"rank\":1,\"source\":\"app.log\",\"kind\":\"line\",\"line\":2,\"score\":0.5,\"text\":\"kernel panic\",\"occurrences\":1,\"mode\":\"lexical\",\"dense\":null,\"lexical\":0.5}`

func ranWith(stdout string) *bindings {
	return &bindings{world: &scenario.World{Ran: true, Result: runner.Result{Stdout: stdout}}}
}

func TestJSONRPCLinesAcceptResponses(t *testing.T) {
	b := ranWith(strings.Join([]string{
		`{"jsonrpc":"2.0","id":1,"result":{}}`,
		`{"jsonrpc":"2.0","id":"a","error":{"code":-32601,"message":"x"}}`,
		`{"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}}`,
	}, "\n") + "\n")
	if err := b.stdoutLinesAreJSONRPC(); err != nil {
		t.Fatal(err)
	}
}

func TestJSONRPCLinesRejectOtherStdout(t *testing.T) {
	for name, stdout := range map[string]string{
		"empty":           "",
		"banner":          "listening\n",
		"no newline":      `{"jsonrpc":"2.0","id":1,"result":{}}`,
		"wrong version":   `{"jsonrpc":"1.0","id":1,"result":{}}` + "\n",
		"no id":           `{"jsonrpc":"2.0","result":{}}` + "\n",
		"float id":        `{"jsonrpc":"2.0","id":1.5,"result":{}}` + "\n",
		"array id":        `{"jsonrpc":"2.0","id":[1],"result":{}}` + "\n",
		"neither":         `{"jsonrpc":"2.0","id":1}` + "\n",
		"both":            `{"jsonrpc":"2.0","id":1,"result":{},"error":{}}` + "\n",
		"not an object":   `[1]` + "\n",
		"trailing data":   `{"jsonrpc":"2.0","id":1,"result":{}} {}` + "\n",
		"a match row too": `{"schema_version":2,"rank":1}` + "\n",
	} {
		if err := ranWith(stdout).stdoutLinesAreJSONRPC(); err == nil {
			t.Errorf("%s: expected an error", name)
		}
	}
}

func TestStdoutLineHasValue(t *testing.T) {
	b := ranWith(`{"jsonrpc":"2.0","id":1,"result":{"serverInfo":{"name":"nesso"},"isError":false,"tools":[{"name":"overview"}],"n":-3}}` + "\n")
	for path, want := range map[string]string{
		"result.serverInfo.name": "nesso",
		"result.isError":         "false",
		"result.tools.0.name":    "overview",
		"result.n":               "-3",
		"id":                     "1",
	} {
		if err := b.stdoutLineHasValue("1", path, want); err != nil {
			t.Errorf("%s: %v", path, err)
		}
	}
	for path, want := range map[string]string{
		"result.serverInfo.name": "other",
		"result.missing":         "x",
		"result.tools.1.name":    "x",
		"result.tools.x.name":    "x",
		"result.n.deeper":        "x",
	} {
		if err := b.stdoutLineHasValue("1", path, want); err == nil {
			t.Errorf("%s: expected an error", path)
		}
	}
	if err := b.stdoutLineHasValue("2", "id", "1"); err == nil {
		t.Error("a line past the end should fail")
	}
	if err := b.stdoutLineHasValue("0", "id", "1"); err == nil {
		t.Error("line 0 should fail")
	}
}

func TestContentBlocks(t *testing.T) {
	line := `{"jsonrpc":"2.0","id":2,"result":{"content":[{"type":"text","text":"` + matchRow + `"},{"type":"text","text":"second row"}],"isError":false}}` + "\n"
	b := ranWith(line)
	if err := b.stdoutLineHasBlocks("1", "2"); err != nil {
		t.Fatal(err)
	}
	if err := b.stdoutLineHasBlocks("1", "3"); err == nil {
		t.Error("expected a count mismatch")
	}
	if err := b.blockIsMatch("1", "1", "1"); err != nil {
		t.Fatal(err)
	}
	if err := b.blockIsMatch("1", "1", "2"); err == nil {
		t.Error("expected a rank mismatch")
	}
	if err := b.blockIsMatch("1", "2", "1"); err == nil {
		t.Error("a row that is not a match should fail")
	}
	if err := b.blockIsMatch("1", "3", "1"); err == nil {
		t.Error("a missing block should fail")
	}
	if err := b.blockContains("1", "2", "second"); err != nil {
		t.Fatal(err)
	}
	if err := b.blockContains("1", "2", "third"); err == nil {
		t.Error("expected a missing fragment")
	}
	if err := b.blockOmits("1", "2", "third"); err != nil {
		t.Fatal(err)
	}
	if err := b.blockOmits("1", "2", "second"); err == nil {
		t.Error("expected the fragment to be found")
	}
	if err := b.blockOmits("1", "3", "x"); err == nil {
		t.Error("a missing block should fail")
	}
	if err := ranWith(`{"jsonrpc":"2.0","id":2,"error":{"code":1,"message":"x"}}`+"\n").stdoutLineHasBlocks("1", "1"); err == nil {
		t.Error("an error response has no content")
	}
}

func TestTextBlockLines(t *testing.T) {
	b := ranWith(`{"jsonrpc":"2.0","id":2,"result":{"content":[{"type":"text","text":"== app.log\n2:disk \"sda\" full x3"}],"isError":false}}` + "\n")
	if err := b.blockHasLines("1", "1", "2"); err != nil {
		t.Fatal(err)
	}
	if err := b.blockHasLines("1", "1", "3"); err == nil {
		t.Error("expected a line count mismatch")
	}
	if err := b.blockLineIs("1", "1", "1", "== app.log"); err != nil {
		t.Fatal(err)
	}
	if err := b.blockLineIs("1", "1", "2", `2:disk \"sda\" full x3`); err != nil {
		t.Fatal(err)
	}
	for _, line := range []string{"0", "3", "x"} {
		if err := b.blockLineIs("1", "1", line, "== app.log"); err == nil {
			t.Errorf("line %s: expected an error", line)
		}
	}
	if err := b.blockLineIs("1", "1", "1", "== other.log"); err == nil {
		t.Error("expected a text mismatch")
	}
	if err := b.blockHasLines("1", "2", "1"); err == nil {
		t.Error("a missing block should fail")
	}
	if err := b.blockLineIs("1", "2", "1", "x"); err == nil {
		t.Error("a missing block should fail")
	}
}

func TestDecodeObjectRejectsTrailingData(t *testing.T) {
	for _, line := range []string{`{"a":1} {"b":2}`, `{"a":1}x`, `{"a":1} 7`} {
		if _, err := decodeObject(line); err == nil {
			t.Errorf("%s: expected an error", line)
		}
	}
	if _, err := decodeObject(`{"a":1}`); err != nil {
		t.Fatal(err)
	}
}

func TestBlockTextMustBeAString(t *testing.T) {
	b := ranWith(`{"jsonrpc":"2.0","id":2,"result":{"content":[{"type":"text","text":7}],"isError":false}}` + "\n")
	if err := b.blockContains("1", "1", "7"); err == nil {
		t.Error("a text that is not a string should fail")
	}
}
