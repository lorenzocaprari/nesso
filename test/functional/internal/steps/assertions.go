// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

package steps

import (
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"

	"github.com/cucumber/godog"
)

func (b *bindings) requireRun() error {
	if !b.world.Ran {
		return errors.New("no nesso command has run in this scenario")
	}
	return nil
}

func (b *bindings) exitCodeIs(want string) error {
	if err := b.requireRun(); err != nil {
		return err
	}
	expected, _ := strconv.Atoi(want)
	result := b.world.Result
	if result.ExitCode != expected {
		return fmt.Errorf("exit code %d, want %d\nstdout:\n%s\nstderr:\n%s",
			result.ExitCode, expected, result.Stdout, result.Stderr)
	}
	return nil
}

func (b *bindings) exitCodeIsNot(unwanted string) error {
	if err := b.requireRun(); err != nil {
		return err
	}
	rejected, _ := strconv.Atoi(unwanted)
	result := b.world.Result
	if result.ExitCode == rejected {
		return fmt.Errorf("exit code is %d\nstdout:\n%s\nstderr:\n%s", result.ExitCode, result.Stdout, result.Stderr)
	}
	return nil
}

func (b *bindings) stream(name string) (string, error) {
	if err := b.requireRun(); err != nil {
		return "", err
	}
	if name == "stdout" {
		return b.world.Result.Stdout, nil
	}
	return b.world.Result.Stderr, nil
}

func phrase(fragment string) string {
	// Feature files write \" for a quote inside a step.
	return strings.ReplaceAll(fragment, `\"`, `"`)
}

func (b *bindings) hostIntraOpFloor() error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	int8Line := "int8: 1 single-thread session"
	fp32Line := "fp32: 1 session, 1 intra-op thread"
	if runtime.GOARCH == "arm64" {
		int8Line = "int8: 1 session, 2 intra-op threads"
		fp32Line = "fp32: 1 session, 2 intra-op threads"
	}
	if !strings.Contains(text, int8Line) || !strings.Contains(text, fp32Line) {
		return fmt.Errorf("stdout does not contain %q and %q:\n%s", int8Line, fp32Line, text)
	}
	return nil
}

func (b *bindings) hostBudgetTwo() error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	int8Line := "int8: 2 single-thread"
	if runtime.GOARCH == "arm64" {
		int8Line = "int8: 1 session, 2 intra-op threads"
	}
	if !strings.Contains(text, int8Line) {
		return fmt.Errorf("stdout does not contain %q:\n%s", int8Line, text)
	}
	return nil
}

func (b *bindings) streamContains(name, fragment string) error {
	text, err := b.stream(name)
	if err != nil {
		return err
	}
	fragment = phrase(fragment)
	if !strings.Contains(text, fragment) {
		return fmt.Errorf("%s does not contain %q:\n%s", name, fragment, text)
	}
	return nil
}

func (b *bindings) streamOmits(name, fragment string) error {
	text, err := b.stream(name)
	if err != nil {
		return err
	}
	fragment = phrase(fragment)
	if strings.Contains(text, fragment) {
		return fmt.Errorf("%s contains %q:\n%s", name, fragment, text)
	}
	return nil
}

func (b *bindings) optionHelpAtMost(flag, limit string) error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	maxLines, convErr := strconv.Atoi(limit)
	if convErr != nil {
		return convErr
	}
	count, err := optionHelpLines(text, flag)
	if err != nil {
		return err
	}
	if count > maxLines {
		return fmt.Errorf("%s help is %d lines, want at most %d\n%s", flag, count, maxLines, text)
	}
	return nil
}

func optionHelpLines(text, flag string) (int, error) {
	lines := strings.Split(strings.TrimRight(text, "\n"), "\n")
	start := -1
	for i, line := range lines {
		if strings.Contains(line, flag) {
			start = i
			break
		}
	}
	if start < 0 {
		return 0, fmt.Errorf("stdout has no %s help:\n%s", flag, text)
	}
	count := 1
	for i := start + 1; i < len(lines); i++ {
		trimmed := strings.TrimLeft(lines[i], " ")
		if trimmed == "" || strings.HasPrefix(trimmed, "-") || strings.HasSuffix(strings.TrimRight(trimmed, " "), ":") {
			break
		}
		count++
	}
	return count, nil
}

var textMatchScore = regexp.MustCompile(`(?:line|element) \d+: ([0-9]+\.[0-9]+): (.*)$`)

func matchBodyScore(line string) (string, string, error) {
	if strings.HasPrefix(strings.TrimSpace(line), "{") {
		var row struct {
			Text  string          `json:"text"`
			Score json.RawMessage `json:"score"`
		}
		if err := json.Unmarshal([]byte(line), &row); err != nil {
			return "", "", fmt.Errorf("stdout row is not JSON: %s", line)
		}
		return row.Text, string(row.Score), nil
	}
	match := textMatchScore.FindStringSubmatch(line)
	if match == nil {
		return "", "", fmt.Errorf("stdout match line has no score: %s", line)
	}
	return match[2], match[1], nil
}

func (b *bindings) idVariantsShareScore() error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	scoreTexts := map[string]map[string]struct{}{}
	for _, line := range strings.Split(strings.TrimRight(text, "\n"), "\n") {
		if line == "" {
			continue
		}
		body, score, parseErr := matchBodyScore(line)
		if parseErr != nil {
			return parseErr
		}
		if scoreTexts[score] == nil {
			scoreTexts[score] = map[string]struct{}{}
		}
		scoreTexts[score][body] = struct{}{}
	}
	for _, bodies := range scoreTexts {
		if len(bodies) >= 2 {
			return nil
		}
	}
	return fmt.Errorf("no two different lines share a score:\n%s", text)
}

func (b *bindings) sharedTextSharesScore() error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	scoreByText := map[string]string{}
	shared := 0
	for _, line := range strings.Split(strings.TrimRight(text, "\n"), "\n") {
		if line == "" {
			continue
		}
		var body, score string
		if strings.HasPrefix(strings.TrimSpace(line), "{") {
			var row struct {
				Text  string          `json:"text"`
				Score json.RawMessage `json:"score"`
			}
			if err := json.Unmarshal([]byte(line), &row); err != nil {
				return fmt.Errorf("stdout row is not JSON: %s", line)
			}
			body = row.Text
			score = string(row.Score)
		} else {
			match := textMatchScore.FindStringSubmatch(line)
			if match == nil {
				return fmt.Errorf("stdout match line has no score: %s", line)
			}
			score = match[1]
			body = match[2]
		}
		if previous, ok := scoreByText[body]; ok {
			shared++
			if previous != score {
				return fmt.Errorf("text %q scored %s and %s\n%s", body, previous, score, text)
			}
		} else {
			scoreByText[body] = score
		}
	}
	if shared == 0 {
		return fmt.Errorf("stdout has no repeated text:\n%s", text)
	}
	return nil
}

// checkMatchRecord checks one JSON match record: the keys of RenderMatchJson in
// order, and the type of each value. `where` names the record in an error.
func checkMatchRecord(where, line string, rank int) error {
	want := []string{"schema_version", "rank", "source", "kind", "line", "score", "text", "occurrences", "mode", "dense", "lexical"}
	decoder := json.NewDecoder(strings.NewReader(line))
	token, err := decoder.Token()
	if err != nil {
		return fmt.Errorf("%s is not JSON: %s", where, line)
	}
	delim, ok := token.(json.Delim)
	if !ok || delim != '{' {
		return fmt.Errorf("%s is not a JSON object: %s", where, line)
	}
	keys := make([]string, 0, len(want))
	values := map[string]json.RawMessage{}
	for decoder.More() {
		keyToken, keyErr := decoder.Token()
		if keyErr != nil {
			return fmt.Errorf("%s: %w", where, keyErr)
		}
		key, keyOK := keyToken.(string)
		if !keyOK {
			return fmt.Errorf("%s has a non-string key", where)
		}
		var raw json.RawMessage
		if decodeErr := decoder.Decode(&raw); decodeErr != nil {
			return fmt.Errorf("%s key %s: %w", where, key, decodeErr)
		}
		keys = append(keys, key)
		values[key] = raw
	}
	end, endErr := decoder.Token()
	if endErr != nil {
		return fmt.Errorf("%s: %w", where, endErr)
	}
	endDelim, endOK := end.(json.Delim)
	if !endOK || endDelim != '}' {
		return fmt.Errorf("%s does not end the object: %s", where, line)
	}
	if decoder.More() {
		return fmt.Errorf("%s has trailing data: %s", where, line)
	}
	if len(keys) != len(want) {
		return fmt.Errorf("%s keys %v, want %v\n%s", where, keys, want, line)
	}
	for keyIndex := range want {
		if keys[keyIndex] != want[keyIndex] {
			return fmt.Errorf("%s keys %v, want %v\n%s", where, keys, want, line)
		}
	}
	if string(values["schema_version"]) != "2" {
		return fmt.Errorf("%s schema_version %s", where, values["schema_version"])
	}
	if string(values["rank"]) != strconv.Itoa(rank) {
		return fmt.Errorf("%s rank %s, want %d", where, values["rank"], rank)
	}
	kind := string(values["kind"])
	if kind != `"line"` && kind != `"element"` {
		return fmt.Errorf("%s kind %s", where, kind)
	}
	if _, lineErr := strconv.ParseUint(string(values["line"]), 10, 64); lineErr != nil {
		return fmt.Errorf("%s line %s", where, values["line"])
	}
	score := string(values["score"])
	if _, scoreErr := strconv.ParseFloat(score, 64); scoreErr != nil || strings.ContainsAny(score, "\"',") {
		return fmt.Errorf("%s score %s", where, score)
	}
	if sourceErr := json.Unmarshal(values["source"], new(string)); sourceErr != nil {
		return fmt.Errorf("%s source: %w", where, sourceErr)
	}
	if textErr := json.Unmarshal(values["text"], new(string)); textErr != nil {
		return fmt.Errorf("%s text: %w", where, textErr)
	}
	occurrences, occErr := strconv.ParseUint(string(values["occurrences"]), 10, 32)
	if occErr != nil || occurrences < 1 {
		return fmt.Errorf("%s occurrences %s", where, values["occurrences"])
	}
	modeRaw := string(values["mode"])
	if modeRaw != `"dense"` && modeRaw != `"hybrid"` && modeRaw != `"lexical"` {
		return fmt.Errorf("%s mode %s", where, modeRaw)
	}
	for _, key := range []string{"dense", "lexical"} {
		raw := string(values[key])
		if raw == "null" {
			continue
		}
		if _, err := strconv.ParseFloat(raw, 64); err != nil || strings.ContainsAny(raw, "\"',") {
			return fmt.Errorf("%s %s %s", where, key, raw)
		}
	}
	return nil
}

func (b *bindings) stdoutLinesAreJsonMatches() error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	trimmed := strings.TrimRight(text, "\n")
	if trimmed == "" {
		return errors.New("stdout has no JSON lines")
	}
	for index, line := range strings.Split(trimmed, "\n") {
		if err := checkMatchRecord(fmt.Sprintf("stdout line %d", index+1), line, index+1); err != nil {
			return err
		}
	}
	return nil
}

func (b *bindings) stdoutLineCountIs(want string) error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	expected, convErr := strconv.Atoi(want)
	if convErr != nil {
		return convErr
	}
	trimmed := strings.TrimRight(text, "\n")
	count := 0
	if trimmed != "" {
		count = strings.Count(trimmed, "\n") + 1
	}
	if count != expected {
		return fmt.Errorf("stdout has %d lines, want %d\n%s", count, expected, text)
	}
	return nil
}

func (b *bindings) streamIsEmpty(name string) error {
	text, err := b.stream(name)
	if err != nil {
		return err
	}
	if text != "" {
		return fmt.Errorf("%s is not empty:\n%s", name, text)
	}
	return nil
}

// stdoutIs compares stdout byte for byte with the doc string and a final
// newline. The scenario directory reads as {dir}.
func (b *bindings) stdoutIs(content *godog.DocString) error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	want := content.Content + "\n"
	if text != want {
		return fmt.Errorf("stdout differs\nwant:\n%s\ngot:\n%s", want, text)
	}
	return nil
}

// provisionalRefreshContains checks the `--json --provisional` records of one
// update for a fragment.
func (b *bindings) provisionalRefreshContains(refresh, fragment string) error {
	text, err := b.stream("stdout")
	if err != nil {
		return err
	}
	marker := fmt.Sprintf(`,"final":false,"refresh":%s}`, refresh)
	fragment = phrase(fragment)
	records := 0
	for _, line := range strings.Split(text, "\n") {
		if !strings.HasSuffix(line, marker) {
			continue
		}
		records++
		if strings.Contains(line, fragment) {
			return nil
		}
	}
	if records == 0 {
		return fmt.Errorf("stdout has no records for refresh %s:\n%s", refresh, text)
	}
	return fmt.Errorf("refresh %s does not contain %q:\n%s", refresh, fragment, text)
}

// fileIsAbsent checks that nothing exists at name in the scenario directory.
func (b *bindings) fileIsAbsent(name string) error {
	if _, err := os.Lstat(filepath.Join(b.world.Dir, name)); err == nil {
		return fmt.Errorf("%s exists", name)
	} else if !errors.Is(err, fs.ErrNotExist) {
		return err
	}
	return nil
}

// fileExists checks that a regular file exists at name in the scenario directory.
func (b *bindings) fileExists(name string) error {
	info, err := os.Stat(filepath.Join(b.world.Dir, name))
	if err != nil {
		return err
	}
	if !info.Mode().IsRegular() {
		return fmt.Errorf("%s is not a regular file", name)
	}
	return nil
}
