Feature: index and search
  index writes a corpus and search reads it back.

  Scenario: search finds a line that index stored
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    And stderr contains "Indexed "
    And stderr contains "{dir}/corpus.nesso"
    And stdout does not contain "the AMX guard is not in effect"
    And stderr does not contain "the AMX guard is not in effect"
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "line 1:"
    And stdout does not contain "the AMX guard is not in effect"
    And stderr does not contain "the AMX guard is not in effect"

  Scenario: search prefixes the source after several files were indexed
    Given a file "app.log" with:
      """
      database connection refused
      """
    And a file "other.log" with:
      """
      unrelated noise
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log {dir}/other.log
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "{dir}/app.log:line 1:"

  Scenario: search warns when an indexed source changes
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    Given a file "app.log" with:
      """
      database connection refused
      changed after indexing
      """
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr contains "changed since indexing"
    And stderr contains "{dir}/app.log"

  Scenario: search warns when only the source mtime changes
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    Given the file "app.log" is touched
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stderr contains "changed since indexing"

  Scenario: search warns when an indexed source is missing
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    Given the file "app.log" is removed
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr contains "is missing"
    And stderr contains "{dir}/app.log"

  Scenario: an empty log is not indexed
    Given an empty file "empty.log"
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/empty.log
    Then the exit code is 1
    And stdout is empty
    And stderr contains "no indexable lines"
    And stderr contains "{dir}/empty.log"
    And stderr contains "the file is empty"
    And stderr contains "--json-field"
    And stderr does not contain "Indexed"
    And stderr does not contain "Error:"
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 2
    And stdout is empty
    And stderr contains "File does not exist"
    And stderr does not contain "the corpus is empty"

  Scenario: a JSON file with no indexable field is not indexed
    Given a file "events.json" with:
      """
      {"host": "web"}
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/events.json
    Then the exit code is 1
    And stdout is empty
    And stderr contains "no indexable lines"
    And stderr contains "{dir}/events.json"
    And stderr contains "1 line has no \"message\" field (set --json-field)"
    And stderr does not contain "Skipped "
    And stderr does not contain "Indexed"
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 2
    And stderr contains "File does not exist"

  Scenario: search reads a checked-in corpus
    When I run nesso with arguments search "database connection error" -i {fixture}/one-chunk.nesso --mode dense
    Then the exit code is 0
    And stdout contains "checked in line"
    And stdout contains "line 1:"

  Scenario: search json rows count lines that share text
    Given a file "app.log" with:
      """
      database connection refused
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" --json -k 2 -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "\"schema_version\":2"
    And stdout contains "\"occurrences\":2"
    And stdout contains "\"kind\":\"line\""
    And lines that share text share a score
    And stderr is empty

  Scenario: search json counts lines that share a masked id
    Given a file "blocks.log" with:
      """
      PacketResponder 1 for block blk_38865049064139660 terminating
      PacketResponder 0 for block blk_-6952295868487656571 terminating
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/blocks.log
    Then the exit code is 0
    When I run nesso with arguments search "block terminating" --mode dense --json -k 2 -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "\"schema_version\":2"
    And stdout contains "\"occurrences\":2"
    And stdout contains "blk_38865049064139660"
    And stdout contains "blk_-6952295868487656571"
    And lines that differ only by an id share a score
    And stderr is empty

  Scenario: indexing reports truncated lines
    Given a file "long.log" with:
      """
      keep this line
      """
    And a line of 5000 "x" in "long.log"
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/long.log
    Then the exit code is 0
    And stderr contains "Truncated "
    And stderr contains "Indexed "
    And stderr does not contain "Skipped "

  # JSON Lines contract. Separate from the scenarios above so a later rebase stays local.

  Scenario: json search prints one object per corpus match
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" --json -k 1 -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "\"source\":\"{dir}/app.log\""
    And stdout contains "\"kind\":\"line\""
    And every stdout line is a JSON match
    And running nesso again prints the same stdout

  Scenario: search ranking matches grep for every thread budget
    Given 8 lines "database connection refused" in "app.log"
    And 8 lines "payment timeout after retry" in "app.log"
    When I run nesso with arguments index --threads 1 -o {dir}/one.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments index --threads 4 -o {dir}/four.nesso {dir}/app.log
    Then the exit code is 0
    And the files "{dir}/one.nesso" and "{dir}/four.nesso" have the same bytes
    When I run nesso with arguments index --threads 7 -o {dir}/seven.nesso {dir}/app.log
    Then the exit code is 0
    And the files "{dir}/one.nesso" and "{dir}/seven.nesso" have the same bytes
    When I run nesso with arguments grep "database connection error" --threads 1 -k 8 {dir}/app.log
    Then the exit code is 0
    When running nesso with arguments search "database connection error" --threads 1 -k 8 -i {dir}/one.nesso prints the same stdout
    When running nesso with arguments search "database connection error" --threads 4 -k 8 -i {dir}/four.nesso prints the same stdout
    When running nesso with arguments search "database connection error" --threads 7 -k 8 -i {dir}/seven.nesso prints the same stdout

  Scenario: json search keeps a stale-source warning on stderr
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    Given the file "app.log" is touched
    When I run nesso with arguments search "database connection error" --json -i {dir}/corpus.nesso
    Then the exit code is 0
    And stderr contains "changed since indexing"
    And stderr contains "{dir}/app.log"
    And stdout does not contain "Warning"
    And stdout contains "\"source\":\"{dir}/app.log\""
    And every stdout line is a JSON match

  Scenario: index and grep embed a header line's message alike
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z db01 api[7]: payment declined by gateway
      Jun  9 06:06:20 combo sshd[42]: authentication failure for root
      081109 203615 148 INFO dfs.DataNode$PacketResponder: block terminating
      [Sun Dec 04 04:47:44 2005] [error] mod_jk child in error state
      payment timeout without a header
      """
    When I run nesso with arguments index --threads 1 -o {dir}/one.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments index --threads 4 -o {dir}/four.nesso {dir}/app.log
    Then the exit code is 0
    And the files "{dir}/one.nesso" and "{dir}/four.nesso" have the same bytes
    When I run nesso with arguments search "payment was declined" --mode dense --json -k 5 -i {dir}/one.nesso
    Then the exit code is 0
    And stderr does not contain "indexing policy differs"
    And stdout contains "\"text\":\"2026-11-23T10:00:00Z db01 api[7]: payment declined by gateway\""
    When I run nesso with arguments grep "payment was declined" --mode dense --json -k 5 --threads 1 {dir}/app.log
    Then the exit code is 0
    When running nesso with arguments search "payment was declined" --mode dense --json -k 5 --threads 1 -i {dir}/one.nesso prints the same stdout
    When running nesso with arguments search "payment was declined" --mode dense --json -k 5 --threads 4 -i {dir}/four.nesso prints the same stdout

  Scenario: search warns on a corpus that embedded whole lines
    When I run nesso with arguments search "database connection error" -i {fixture}/whole-line.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr contains "Warning: corpus indexing policy differs from this nesso; search results may differ."
