// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

package steps

import (
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"

	"github.com/lorenzocaprari/nesso/test/functional/internal/normalize"
	"github.com/lorenzocaprari/nesso/test/functional/internal/runner"
)

// setCacheHome points XDG_CACHE_HOME at a directory inside the scenario
// directory, so a scenario never writes the real user cache.
func (b *bindings) setCacheHome(name string) error {
	target, err := b.scenarioPath(name)
	if err != nil {
		return err
	}
	return b.setEnv("XDG_CACHE_HOME", target)
}

// cacheFiles lists the regular files under a scenario directory, and how many
// of them are published cache segments. A missing directory has none.
// It creates nothing, so it never plants a directory in the cache.
func (b *bindings) cacheFiles(name string) (files int, segments int, err error) {
	relative := filepath.FromSlash(name)
	if !filepath.IsLocal(relative) {
		return 0, 0, fmt.Errorf("path %q escapes the scenario directory", name)
	}
	root := filepath.Join(b.world.Dir, relative)
	walkErr := filepath.WalkDir(root, func(path string, entry fs.DirEntry, walk error) error {
		if walk != nil {
			if errors.Is(walk, fs.ErrNotExist) {
				return nil
			}
			return walk
		}
		if !entry.Type().IsRegular() {
			return nil
		}
		files++
		base := entry.Name()
		if strings.HasPrefix(base, "seg-") && strings.HasSuffix(base, ".nec") {
			segments++
		}
		return nil
	})
	return files, segments, walkErr
}

func (b *bindings) directoryHasSegments(name string) error {
	_, segments, err := b.cacheFiles(name)
	if err != nil {
		return err
	}
	if segments == 0 {
		return fmt.Errorf("%s holds no cache segment", name)
	}
	return nil
}

func (b *bindings) directoryHasNoSegments(name string) error {
	_, segments, err := b.cacheFiles(name)
	if err != nil {
		return err
	}
	if segments != 0 {
		return fmt.Errorf("%s holds %d cache segments", name, segments)
	}
	return nil
}

func (b *bindings) directoryHasNoFiles(name string) error {
	files, _, err := b.cacheFiles(name)
	if err != nil {
		return err
	}
	if files != 0 {
		return fmt.Errorf("%s holds %d files", name, files)
	}
	return nil
}

// setDirectoryMode creates the directory when it is missing and sets its mode.
func (b *bindings) setDirectoryMode(name, mode string) error {
	target, err := b.scenarioPath(name)
	if err != nil {
		return err
	}
	bits, err := strconv.ParseUint(mode, 8, 32)
	if err != nil {
		return fmt.Errorf("mode %q is not octal: %w", mode, err)
	}
	if err := os.MkdirAll(target, 0o700); err != nil {
		return err
	}
	return os.Chmod(target, fs.FileMode(bits))
}

// concurrentRunsMatch starts two nesso processes at once with the same
// arguments and environment and requires each to print the stdout of the
// last run.
func (b *bindings) concurrentRunsMatch(commandLine string) error {
	if err := b.requireRun(); err != nil {
		return err
	}
	binary := os.Getenv(binaryEnv)
	args, err := runner.SplitArguments(commandLine)
	if err != nil {
		return err
	}
	fixture := os.Getenv(fixtureEnv)
	for i := range args {
		args[i] = normalize.ExpandDir(args[i], b.world.Dir, fixture)
	}
	results := make([]runner.Result, 2)
	errs := make([]error, 2)
	var group sync.WaitGroup
	for i := range results {
		group.Add(1)
		go func(slot int) {
			defer group.Done()
			results[slot], errs[slot] = runner.Run(binary, args, b.world.Dir, b.world.Stdin, b.world.Env, runner.Terminals{}, "")
		}(i)
	}
	group.Wait()
	want := b.world.Result.Stdout
	for i, result := range results {
		if errs[i] != nil {
			return errs[i]
		}
		if result.ExitCode != b.world.Result.ExitCode {
			return fmt.Errorf("run %d exit code %d, want %d\nstderr:\n%s", i+1, result.ExitCode, b.world.Result.ExitCode, result.Stderr)
		}
		if got := normalize.Output(result.Stdout, b.world.Dir, fixture); got != want {
			return fmt.Errorf("run %d stdout differs\nwant:\n%s\ngot:\n%s", i+1, want, got)
		}
	}
	return nil
}
