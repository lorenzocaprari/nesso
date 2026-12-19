// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

package steps

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"strconv"
	"strings"

	"github.com/cucumber/godog"
)

// The steps of mcp.feature. A session is the scenario's stdin, one JSON-RPC
// message per line, run as `nesso mcp`; stdin then ends, so nesso exits 0.

// rpcLine returns stdout line `number` (from 1) decoded as a JSON object.
func (b *bindings) rpcLine(number string) (map[string]any, error) {
	text, err := b.stream("stdout")
	if err != nil {
		return nil, err
	}
	index, err := strconv.Atoi(number)
	if err != nil || index < 1 {
		return nil, fmt.Errorf("bad line number %q", number)
	}
	lines := strings.Split(strings.TrimRight(text, "\n"), "\n")
	if text == "" || index > len(lines) {
		return nil, fmt.Errorf("stdout has no line %d:\n%s", index, text)
	}
	return decodeObject(lines[index-1])
}

func decodeObject(line string) (map[string]any, error) {
	decoder := json.NewDecoder(strings.NewReader(line))
	decoder.UseNumber()
	var value any
	if err := decoder.Decode(&value); err != nil {
		return nil, fmt.Errorf("not JSON: %s", line)
	}
	var extra any
	if err := decoder.Decode(&extra); !errors.Is(err, io.EOF) {
		return nil, fmt.Errorf("trailing data after the JSON value: %s", line)
	}
	object, ok := value.(map[string]any)
	if !ok {
		return nil, fmt.Errorf("not a JSON object: %s", line)
	}
	return object, nil
}

// lookup follows a dotted path through objects and arrays, as in
// result.content.0.text.
func lookup(root any, path string) (any, error) {
	current := root
	for _, segment := range strings.Split(path, ".") {
		switch node := current.(type) {
		case map[string]any:
			next, ok := node[segment]
			if !ok {
				return nil, fmt.Errorf("no %q in %q", segment, path)
			}
			current = next
		case []any:
			position, err := strconv.Atoi(segment)
			if err != nil || position < 0 || position >= len(node) {
				return nil, fmt.Errorf("no element %q in %q", segment, path)
			}
			current = node[position]
		default:
			return nil, fmt.Errorf("%q is not an object or an array in %q", segment, path)
		}
	}
	return current, nil
}

// asText is the string itself, or the JSON text of any other value.
func asText(value any) string {
	if text, ok := value.(string); ok {
		return text
	}
	encoded, err := json.Marshal(value)
	if err != nil {
		return fmt.Sprint(value)
	}
	return string(encoded)
}

// isJSONRPCMessage checks a JSON-RPC 2.0 response: the version, an id that is
// null, a string, or an integer, and one of result or error.
func isJSONRPCMessage(line string) error {
	message, err := decodeObject(line)
	if err != nil {
		return err
	}
	if message["jsonrpc"] != "2.0" {
		return fmt.Errorf("jsonrpc is not 2.0: %s", line)
	}
	id, hasID := message["id"]
	if !hasID {
		return fmt.Errorf("no id: %s", line)
	}
	if number, isNumber := id.(json.Number); isNumber {
		if _, intErr := number.Int64(); intErr != nil {
			return fmt.Errorf("id is not an integer: %s", line)
		}
	} else if _, isString := id.(string); !isString && id != nil {
		return fmt.Errorf("id is not null, a string, or an integer: %s", line)
	}
	_, hasResult := message["result"]
	_, hasError := message["error"]
	if hasResult == hasError {
		return fmt.Errorf("needs exactly one of result and error: %s", line)
	}
	return nil
}

// stdoutLinesAreJSONRPC is the stdout rule of nesso mcp: every line is one
// JSON-RPC message, so no log or banner text got through.
func (b *bindings) stdoutLinesAreJSONRPC() error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	if text == "" {
		return errors.New("stdout is empty")
	}
	if !strings.HasSuffix(text, "\n") {
		return fmt.Errorf("stdout does not end with a newline:\n%s", text)
	}
	for index, line := range strings.Split(strings.TrimSuffix(text, "\n"), "\n") {
		if err := isJSONRPCMessage(line); err != nil {
			return fmt.Errorf("stdout line %d: %w", index+1, err)
		}
	}
	return nil
}

func (b *bindings) stdoutLineHasValue(number, path, want string) error {
	message, err := b.rpcLine(number)
	if err != nil {
		return err
	}
	value, err := lookup(message, path)
	if err != nil {
		return fmt.Errorf("stdout line %s: %w", number, err)
	}
	want = phrase(want)
	if got := asText(value); got != want {
		return fmt.Errorf("stdout line %s %s is %s, want %s", number, path, got, want)
	}
	return nil
}

// stdoutLinesShareValue checks that two response lines hold the same value at path.
func (b *bindings) stdoutLinesShareValue(first, second, path string) error {
	values := make([]string, 0, 2)
	for _, number := range []string{first, second} {
		message, err := b.rpcLine(number)
		if err != nil {
			return err
		}
		value, err := lookup(message, path)
		if err != nil {
			return fmt.Errorf("stdout line %s: %w", number, err)
		}
		values = append(values, asText(value))
	}
	if values[0] != values[1] {
		return fmt.Errorf("stdout lines %s and %s differ at %s:\n%s\n%s", first, second, path, values[0], values[1])
	}
	return nil
}

func (b *bindings) stdoutLineHasBlocks(number, count string) error {
	message, err := b.rpcLine(number)
	if err != nil {
		return err
	}
	value, err := lookup(message, "result.content")
	if err != nil {
		return fmt.Errorf("stdout line %s: %w", number, err)
	}
	blocks, ok := value.([]any)
	if !ok {
		return fmt.Errorf("stdout line %s: result.content is not an array", number)
	}
	if want, convErr := strconv.Atoi(count); convErr != nil || len(blocks) != want {
		return fmt.Errorf("stdout line %s has %d content blocks, want %s", number, len(blocks), count)
	}
	return nil
}

// block returns the text of content block `position` (from 1) of stdout line
// `number`, after checking that it is a text block.
func (b *bindings) block(number, position string) (string, error) {
	message, err := b.rpcLine(number)
	if err != nil {
		return "", err
	}
	index, err := strconv.Atoi(position)
	if err != nil || index < 1 {
		return "", fmt.Errorf("bad block number %q", position)
	}
	kind, err := lookup(message, fmt.Sprintf("result.content.%d.type", index-1))
	if err != nil || kind != "text" {
		return "", fmt.Errorf("stdout line %s has no text block %s", number, position)
	}
	value, err := lookup(message, fmt.Sprintf("result.content.%d.text", index-1))
	if err != nil {
		return "", err
	}
	text, ok := value.(string)
	if !ok {
		return "", fmt.Errorf("stdout line %s content block %s has a text that is not a string", number, position)
	}
	return text, nil
}

func (b *bindings) blockIsMatch(number, position, rank string) error {
	text, err := b.block(number, position)
	if err != nil {
		return err
	}
	want, err := strconv.Atoi(rank)
	if err != nil {
		return err
	}
	return checkMatchRecord(fmt.Sprintf("stdout line %s content block %s", number, position), text, want)
}

func (b *bindings) blockContains(number, position, fragment string) error {
	text, err := b.block(number, position)
	if err != nil {
		return err
	}
	if fragment = phrase(fragment); !strings.Contains(text, fragment) {
		return fmt.Errorf("stdout line %s content block %s does not contain %q:\n%s", number, position, fragment, text)
	}
	return nil
}

func (b *bindings) blockOmits(number, position, fragment string) error {
	text, err := b.block(number, position)
	if err != nil {
		return err
	}
	if fragment = phrase(fragment); strings.Contains(text, fragment) {
		return fmt.Errorf("stdout line %s content block %s contains %q:\n%s", number, position, fragment, text)
	}
	return nil
}

// blockLines splits content block `position` of stdout line `number` on '\n'.
// A compact text block has no final newline.
func (b *bindings) blockLines(number, position string) ([]string, error) {
	text, err := b.block(number, position)
	if err != nil {
		return nil, err
	}
	return strings.Split(text, "\n"), nil
}

func (b *bindings) blockHasLines(number, position, count string) error {
	lines, err := b.blockLines(number, position)
	if err != nil {
		return err
	}
	if want, convErr := strconv.Atoi(count); convErr != nil || len(lines) != want {
		return fmt.Errorf("stdout line %s content block %s has %d lines, want %s:\n%s", number, position, len(lines), count, strings.Join(lines, "\n"))
	}
	return nil
}

func (b *bindings) blockLineIs(number, position, line, want string) error {
	lines, err := b.blockLines(number, position)
	if err != nil {
		return err
	}
	index, err := strconv.Atoi(line)
	if err != nil || index < 1 || index > len(lines) {
		return fmt.Errorf("stdout line %s content block %s has no line %s:\n%s", number, position, line, strings.Join(lines, "\n"))
	}
	if want = phrase(want); lines[index-1] != want {
		return fmt.Errorf("stdout line %s content block %s line %s is %q, want %q", number, position, line, lines[index-1], want)
	}
	return nil
}

func (b *bindings) blockIs(number, position string, content *godog.DocString) error {
	text, err := b.block(number, position)
	if err != nil {
		return err
	}
	if text != content.Content {
		var diff bytes.Buffer
		fmt.Fprintf(&diff, "stdout line %s content block %s differs\nwant:\n%s\ngot:\n%s", number, position, content.Content, text)
		return errors.New(diff.String())
	}
	return nil
}
