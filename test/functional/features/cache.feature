Feature: Opt-in embedding cache
  `grep --cache` and `index --cache` (or NESSO_CACHE=1) reuse embeddings stored under the user cache
  directory. A run with the cache prints what a run without it prints. Every scenario points
  XDG_CACHE_HOME into its own directory, so no scenario writes the real user cache.

  Background:
    Given a file "app.log" with:
      """
      database connection refused
      payment timeout after 30s
      database connection refused
      2026-11-23T10:00:00Z node1 payments[7]: ERROR gateway declined payment 7
      disk almost full on node 3
      """
    And the cache home is "xdg"

  Scenario: a second grep with --cache prints the first run's stdout
    When I run nesso with arguments grep "database connection error" {dir}/app.log --cache
    Then the exit code is 0
    And the directory "xdg/nesso/embeddings/v1" has cache segments
    And running nesso again prints the same stdout
    And running nesso with arguments grep "database connection error" {dir}/app.log prints the same stdout

  Scenario: a grep with the cache prints what a grep without it prints, in every output form
    When I run nesso with arguments grep "payment timeout" {dir}/app.log --json -k 2 --mode hybrid
    Then the exit code is 0
    And running nesso with arguments grep "payment timeout" {dir}/app.log --json -k 2 --mode hybrid --cache prints the same stdout
    And running nesso with arguments grep "payment timeout" {dir}/app.log --json -k 2 --mode hybrid --cache prints the same stdout
    And the directory "xdg/nesso/embeddings/v1" has cache segments

  Scenario: without --cache nothing is written to the cache directory
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And the directory "xdg" has no files
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    And the directory "xdg" has no files

  Scenario: NESSO_CACHE=1 turns the cache on like --cache
    Given the environment variable "NESSO_CACHE" is "1"
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And the directory "xdg/nesso/embeddings/v1" has cache segments
    And running nesso again prints the same stdout

  Scenario: an empty NESSO_CACHE leaves the cache off and --cache still turns it on
    Given the environment variable "NESSO_CACHE" is ""
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And the directory "xdg" has no files
    When I run nesso with arguments grep "database connection error" {dir}/app.log --cache
    Then the exit code is 0
    And the directory "xdg/nesso/embeddings/v1" has cache segments

  Scenario Outline: a bad cache setting is a usage error
    Given the environment variable "<name>" is "<value>"
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 2
    And stdout is empty
    And stderr contains "<name>"

    Examples:
      | name                  | value |
      | NESSO_CACHE           | yes   |
      | NESSO_CACHE           | 0     |
      | NESSO_CACHE_MAX_BYTES | 0     |
      | NESSO_CACHE_MAX_BYTES | -5    |

  Scenario Outline: the cache flags belong to grep and index only
    When I run nesso with arguments <arguments>
    Then the exit code is 2
    And stdout is empty

    Examples:
      | arguments                                                  |
      | grep "x" {dir}/app.log --cache-max-bytes 0                 |
      | search "x" -i {dir}/app.log --cache                        |
      | overview {dir}/app.log --cache                             |
      | mcp --cache                                                |
      | mcp --cache-max-bytes 100                                  |

  Scenario: grep and index name the cache flags in their help
    When I run nesso with arguments grep --help
    Then the exit code is 0
    And stdout contains "--cache"
    And stdout contains "--cache-max-bytes"
    When I run nesso with arguments index --help
    Then the exit code is 0
    And stdout contains "--cache"
    And stdout contains "--cache-max-bytes"

  Scenario: lines from stdin are not stored
    Given stdin is:
      """
      database connection refused
      piped secret token
      """
    When I run nesso with arguments grep "database connection error" - --cache
    Then the exit code is 0
    And the directory "xdg" has no cache segments
    And running nesso again prints the same stdout
    And the directory "xdg" has no cache segments

  Scenario: an index with the cache writes the same corpus bytes as one without
    When I run nesso with arguments index -o {dir}/cold.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments index -o {dir}/first.nesso {dir}/app.log --cache
    Then the exit code is 0
    And the directory "xdg/nesso/embeddings/v1" has cache segments
    When I run nesso with arguments index -o {dir}/warm.nesso {dir}/app.log --cache
    Then the exit code is 0
    And the files "{dir}/cold.nesso" and "{dir}/first.nesso" have the same bytes
    And the files "{dir}/cold.nesso" and "{dir}/warm.nesso" have the same bytes

  Scenario: a cache directory others can write is not used
    Given the directory "xdg/nesso" has mode "777"
    When I run nesso with arguments grep "database connection error" {dir}/app.log --cache
    Then the exit code is 0
    And stderr contains "Warning: "
    And the directory "xdg" has no files
    And running nesso with arguments grep "database connection error" {dir}/app.log prints the same stdout

  Scenario: a read-only cache directory still exits as a run without the cache
    When I run nesso with arguments grep "database connection error" {dir}/app.log --cache
    Then the exit code is 0
    Given the directory "xdg/nesso" has mode "500"
    And a file "more.log" with:
      """
      certificate expired for api gateway
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log {dir}/more.log --cache
    Then the exit code is 0
    And running nesso with arguments grep "database connection error" {dir}/app.log {dir}/more.log prints the same stdout
    Given the directory "xdg/nesso" has mode "700"

  Scenario: concurrent runs on one cache print the stdout of a run without it
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And two nesso processes at once with arguments grep "database connection error" {dir}/app.log --cache print the same stdout
    And two nesso processes at once with arguments grep "database connection error" {dir}/app.log --cache print the same stdout

  Scenario: nesso mcp ignores NESSO_CACHE and writes nothing
    Given the environment variable "NESSO_CACHE" is "1"
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"database connection error","files":["app.log"],"mode":"dense"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And the directory "xdg" has no files
