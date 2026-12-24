Feature: grep
  Semantic search over log, JSON, and JSONL files.

  Scenario: a log line is ranked
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And stdout contains "line 1:"
    And stdout contains "database connection refused"
    And stdout does not contain "the AMX guard is not in effect"
    And stderr is empty
    And stderr does not contain "the AMX guard is not in effect"

  Scenario: text output escapes terminal controls in grep and search
    Given a file "controls.log" with hex:
      """
      64 61 74 61 62 61 73 65 20 63 6f 6e 6e 65 63 74 69 6f 6e 20 72 65 66 75 73 65 64 1b 5b 32 4a 07 0a
      """
    When I run nesso with arguments grep "database connection" {dir}/controls.log
    Then the exit code is 0
    And stdout contains "database connection refused\x1B[2J\x07"
    When I run nesso with arguments index -o {dir}/controls.nesso {dir}/controls.log
    Then the exit code is 0
    When I run nesso with arguments search "database connection" -i {dir}/controls.nesso
    Then the exit code is 0
    And stdout contains "database connection refused\x1B[2J\x07"

  Scenario: the same grep prints the same scores
    Given a file "app.log" with:
      """
      database connection refused
      payment timeout after 30s
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And running nesso again prints the same stdout

  Scenario: a JSON message is ranked
    Given a file "one.json" with:
      """
      {"message":"standalone entry"}
      """
    When I run nesso with arguments grep standalone {dir}/one.json
    Then the exit code is 0
    And stdout contains "standalone entry"

  Scenario: extensionless, rotated, and uppercase names are lines
    Given a file "syslog" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/syslog
    Then the exit code is 0
    And stdout contains "database connection refused"
    Given a file "app.log.1" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log.1
    Then the exit code is 0
    And stdout contains "database connection refused"
    Given a file "APP.LOG" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/APP.LOG
    Then the exit code is 0
    And stdout contains "database connection refused"
    Given a file "notes.txt" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/notes.txt
    Then the exit code is 0
    And stdout contains "database connection refused"

  Scenario: a JSON array keeps string message fields
    Given a file "rows.json" with:
      """
      [{"message":"first entry"},{"not_message":"ignored"},{"message":"second entry"}]
      """
    When I run nesso with arguments grep "second entry" {dir}/rows.json
    Then the exit code is 0
    And stdout contains "second entry"
    And stdout contains "element 3:"
    And stderr contains "Skipped 1 line missing the \"message\" field."
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/rows.json
    Then the exit code is 0
    When I run nesso with arguments search "second entry" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "element 3:"

  Scenario: a JSONL file skips objects without a string message
    Given a file "rows.jsonl" with:
      """
      {"message":"database connection refused"}
      {"not_message":"ignored"}
      """
    When I run nesso with arguments grep "database connection error" {dir}/rows.jsonl
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr contains "Skipped 1 line missing the \"message\" field."

  Scenario: empty lines are skipped and overlong lines are truncated
    Given a file "app.log" with:
      """
      keep this line

      """
    And a line of 5000 "x" in "app.log"
    When I run nesso with arguments grep keep {dir}/app.log
    Then the exit code is 0
    And stdout contains "keep this line"
    And stdout contains "xxxxx"
    And stderr contains "Skipped 1 empty line."
    And stderr contains "Truncated 1 line."

  Scenario: whitespace-only log lines are not searched or indexed
    Given a file "spaces.log" with hex:
      """
      20 20 20 0a 09 20 0d 0a 20 6b 65 65 70 20 74 68 69 73 20 6c 69 6e 65 20 0a
      """
    When I run nesso with arguments grep keep {dir}/spaces.log
    Then the exit code is 0
    And stdout contains "line 3:"
    And stdout contains " keep this line"
    And stdout does not contain "line 1:"
    And stdout does not contain "line 2:"
    And stderr contains "Skipped 2 empty lines."
    When I run nesso with arguments index -o {dir}/spaces.nesso {dir}/spaces.log
    Then the exit code is 0
    And stderr contains "Skipped 2 empty lines."
    When I run nesso with arguments search keep -i {dir}/spaces.nesso
    Then the exit code is 0
    And stdout contains "line 3:"
    And stdout does not contain "line 1:"
    And stdout does not contain "line 2:"

  Scenario: blank JSONL lines and string values are skipped
    Given a file "rows.jsonl" with hex:
      """
      20 09 0d 0a
      7b 22 6d 65 73 73 61 67 65 22 3a 22 22 7d 0a
      7b 22 6d 65 73 73 61 67 65 22 3a 22 20 5c 74 20 22 7d 0a
      7b 22 6d 65 73 73 61 67 65 22 3a 22 6b 65 65 70 20 6a 73 6f 6e 22 7d 0a
      """
    When I run nesso with arguments grep keep {dir}/rows.jsonl
    Then the exit code is 0
    And stdout contains "line 4:"
    And stdout does not contain "line 2:"
    And stdout does not contain "line 3:"
    And stderr contains "Skipped 3 empty lines."
    And stderr does not contain "malformed"
    When I run nesso with arguments index -o {dir}/rows.nesso {dir}/rows.jsonl
    Then the exit code is 0
    And stderr contains "Skipped 3 empty lines."
    When I run nesso with arguments search keep -i {dir}/rows.nesso
    Then the exit code is 0
    And stdout contains "line 4:"
    And stdout does not contain "line 2:"
    And stdout does not contain "line 3:"

  Scenario: blank JSON array values retain the remaining element number
    Given a file "rows.json" with:
      """
      [{"message":""},{"message":"   "},{"message":"keep json"}]
      """
    When I run nesso with arguments grep keep {dir}/rows.json
    Then the exit code is 0
    And stdout contains "element 3:"
    And stdout does not contain "element 1:"
    And stdout does not contain "element 2:"
    And stderr contains "Skipped 2 empty lines."
    When I run nesso with arguments index -o {dir}/rows.nesso {dir}/rows.json
    Then the exit code is 0
    And stderr contains "Skipped 2 empty lines."
    When I run nesso with arguments search keep -i {dir}/rows.nesso
    Then the exit code is 0
    And stdout contains "element 3:"
    And stdout does not contain "element 1:"
    And stdout does not contain "element 2:"

  Scenario: whitespace-only stdin lines are skipped
    Given stdin is hex:
      """
      20 09 0d 0a 6b 65 65 70 0a 20 09
      """
    When I run nesso with arguments grep keep -
    Then the exit code is 0
    And stdout contains "-:line 2:"
    And stderr contains "Skipped 2 empty lines."
    When I run nesso with arguments index -o {dir}/stdin.nesso -
    Then the exit code is 0
    And stderr contains "Skipped 2 empty lines."
    When I run nesso with arguments search keep -i {dir}/stdin.nesso
    Then the exit code is 0
    And stdout contains "-:line 2:"

  Scenario: json-field selects which string is ranked
    Given a file "rows.jsonl" with:
      """
      {"message":"ignored text","msg":"database connection refused"}
      """
    When I run nesso with arguments grep "database connection error" --json-field msg {dir}/rows.jsonl
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout does not contain "ignored text"

  Scenario: several files prefix each match with its path
    Given a file "app.log" with:
      """
      database connection refused
      """
    And a file "other.log" with:
      """
      unrelated noise
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log {dir}/other.log
    Then the exit code is 0
    And stdout contains "{dir}/app.log:line 1:"

  Scenario: an uppercase JSON extension is still JSON
    Given a file "rows.JSON" with:
      """
      {"message":"database connection refused"}
      """
    When I run nesso with arguments grep "database connection error" {dir}/rows.JSON
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "line 1:"

  Scenario: grep and index flush a full embedding batch
    Given a file "app.log" with:
      """
      database connection refused
      """
    And 32 lines "heartbeat ok" in "app.log"
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And stdout contains "database connection refused"
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"

  Scenario: a repeated stdin path is read once
    Given stdin is:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" - -
    Then the exit code is 0
    And stdout contains "-:line 1:"
    And stdout contains "database connection refused"

  Scenario: stdin is read as lines
    Given stdin is:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" -
    Then the exit code is 0
    And stdout contains "-:line 1:"
    And stdout contains "database connection refused"
    When I run nesso with arguments index -o {dir}/corpus.nesso -
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "-:line 1:"

  Scenario: grep and index read a piped stdin when no file is given
    Given stdin is:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error"
    Then the exit code is 0
    And stdout contains "-:line 1:"
    And stdout contains "database connection refused"
    And running nesso with arguments grep "database connection error" - prints the same stdout
    When I run nesso with arguments index -o {dir}/corpus.nesso
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" -i {dir}/corpus.nesso
    Then the exit code is 0
    And stdout contains "-:line 1:"

  Scenario: an empty stdin with no file is nothing to rank
    When I run nesso with arguments grep "database connection error"
    Then the exit code is 1
    And stdout is empty
    When I run nesso with arguments index -o {dir}/corpus.nesso
    Then the exit code is 1
    And the file "corpus.nesso" does not exist

  Scenario: a terminal on stdin with no file is a usage error
    Given stdin is a terminal
    When I run nesso with arguments grep "database connection error"
    Then the exit code is 2
    And stdout is empty
    And stderr contains "No input: pass FILE... or pipe text on stdin"
    When I run nesso with arguments index -o {dir}/corpus.nesso
    Then the exit code is 2
    And stderr contains "No input"
    When I run nesso with arguments index
    Then the exit code is 2
    And stderr contains "--output is required"

  Scenario: two skip reasons are joined with and
    Given a file "rows.jsonl" with:
      """
      {"message":"database connection refused"}

      {not json
      """
    When I run nesso with arguments grep "database connection error" {dir}/rows.jsonl -k 2
    Then the exit code is 0
    And stderr contains "Skipped 1 empty line and 1 malformed line."

  Scenario: three skip reasons name the plural and the comma
    Given a file "rows.jsonl" with:
      """
      {"message":"database connection refused"}


      {not json
      {"nope":1}
      {"nope":2}
      """
    When I run nesso with arguments grep "database connection error" {dir}/rows.jsonl
    Then the exit code is 0
    And stderr contains "Skipped 2 empty lines, 1 malformed line, and 2 lines missing the \"message\" field."

  Scenario: a JSONL file with no line that has the field says how to select another
    Given a file "rows.jsonl" with:
      """
      {"body":"request timeout"}
      {"body":"connection reset"}
      {"body":"disk full"}
      {"body":"retry"}
      """
    When I run nesso with arguments grep -k 2 timeout {dir}/rows.jsonl
    Then the exit code is 1
    And stdout is empty
    And stderr contains "no indexable lines; 4 lines have no \"message\" field (set --json-field)"
    And stderr does not contain "Skipped "

  Scenario: skipped empty lines are still counted when no line has the field
    Given a file "rows.jsonl" with:
      """
      {"body":"request timeout"}

      {"body":"retry"}
      """
    When I run nesso with arguments grep timeout {dir}/rows.jsonl
    Then the exit code is 1
    And stdout is empty
    And stderr contains "2 lines have no \"message\" field (set --json-field)"
    And stderr contains "Skipped 1 empty line."
    And stderr does not contain "lines missing the"

  Scenario: stdin longer than the binary probe is read to the end
    Given stdin is a line of 5000 "a"
    When I run nesso with arguments grep a -
    Then the exit code is 0
    And stdout contains "a"

  Scenario: binary stdin is rejected
    Given stdin is hex:
      """
      610062
      """
    When I run nesso with arguments grep a -
    Then the exit code is 2
    And stderr contains "the file is binary"

  Scenario: progress is reported on a terminal
    Given a file "app.log" with:
      """
      database connection refused
      """
    And stderr is a terminal
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr contains "Embedded"
    And stderr contains "lines/s"

  Scenario: provisional results are drawn on a terminal and stdout is unchanged
    Given 1100 distinct lines "database connection refused on host" in "big.log"
    And stderr is a terminal
    And the environment variable "TERM" is "xterm"
    When I run nesso with arguments grep "database connection error" {dir}/big.log
    Then the exit code is 0
    And stderr contains "Provisional (dense) top-5 after 1024/1100 lines:"
    And stderr contains "Embedded 1100/1100 lines"
    And stdout line count is 5
    And running nesso with arguments grep "database connection error" --no-provisional {dir}/big.log prints the same stdout
    And stderr does not contain "Provisional"

  Scenario: quiet mode and a dumb terminal hide the provisional view
    Given 1100 distinct lines "database connection refused on host" in "big.log"
    And stderr is a terminal
    And the environment variable "TERM" is "dumb"
    When I run nesso with arguments grep "database connection error" {dir}/big.log
    Then the exit code is 0
    And stderr contains "Embedded 1100/1100 lines"
    And stderr does not contain "Provisional"
    Given the environment variable "TERM" is "xterm"
    When I run nesso with arguments grep "database connection error" --quiet {dir}/big.log
    Then the exit code is 0
    And stderr does not contain "Provisional"
    And stderr does not contain "Embedded"
    When I run nesso with arguments grep "database connection error" --no-progress {dir}/big.log
    Then the exit code is 0
    And stderr does not contain "Provisional"
    And stderr does not contain "Embedded"
    When I run nesso with arguments index --no-progress -o {dir}/big.nesso {dir}/big.log
    Then the exit code is 0
    And stderr does not contain "Embedded"

  Scenario: --json --provisional adds provisional records that repeat run to run
    Given 1100 distinct lines "database connection refused on host" in "big.log"
    When I run nesso with arguments grep "database connection error" --json --provisional {dir}/big.log
    Then the exit code is 0
    And stdout contains "\"mode\":\"dense\",\"dense\":"
    And stdout contains ",\"final\":false,\"refresh\":1}"
    And stderr does not contain "Provisional"
    And running nesso again prints the same stdout
    And stdout without provisional records is the stdout of nesso with arguments grep "database connection error" --json {dir}/big.log
    And stdout does not contain "\"final\""
    And every stdout line is a JSON match

  Scenario: the window that holds the needle is embedded first
    Given 2100 distinct lines "database connection refused on host" in "big.log"
    And 1 lines "kernel panic on node" in "big.log"
    When I run nesso with arguments grep "kernel panic" --json --provisional {dir}/big.log
    Then the exit code is 0
    And provisional refresh 1 contains "\"text\":\"kernel panic on node 1\""
    And stdout without provisional records is the stdout of nesso with arguments grep "kernel panic" --json {dir}/big.log

  Scenario: lexical grep over three windows prints the input-order bytes
    Given 2100 distinct lines "database connection refused on host" in "big.log"
    And 1 lines "kernel panic on node" in "big.log"
    When I run nesso with arguments grep "kernel panic on host" --mode lexical --json {dir}/big.log
    Then the exit code is 0
    And stdout is:
      """
      {"schema_version":2,"rank":1,"source":"{dir}/big.log","kind":"line","line":2101,"score":15.665007,"text":"kernel panic on node 1","occurrences":1,"mode":"lexical","dense":null,"lexical":15.665007}
      {"schema_version":2,"rank":2,"source":"{dir}/big.log","kind":"line","line":353,"score":0.0010536795,"text":"database connection refused on host on","occurrences":1,"mode":"lexical","dense":null,"lexical":0.0010536795}
      {"schema_version":2,"rank":3,"source":"{dir}/big.log","kind":"line","line":1,"score":0.00095172384,"text":"database connection refused on host a","occurrences":1,"mode":"lexical","dense":null,"lexical":0.00095172384}
      {"schema_version":2,"rank":4,"source":"{dir}/big.log","kind":"line","line":2,"score":0.00095172384,"text":"database connection refused on host b","occurrences":1,"mode":"lexical","dense":null,"lexical":0.00095172384}
      {"schema_version":2,"rank":5,"source":"{dir}/big.log","kind":"line","line":3,"score":0.00095172384,"text":"database connection refused on host c","occurrences":1,"mode":"lexical","dense":null,"lexical":0.00095172384}
      """
    And running nesso with arguments grep "kernel panic on host" --mode lexical --json --threads 2 {dir}/big.log prints the same stdout

  Scenario: an explicit thread count and quiet mode are accepted
    Given a file "edges.jsonl" with:
      """
      {"message":"database\nconnection\rrefused { _ \uD840\uDC00 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"}
      """
    When I run nesso with arguments grep "database connection error" --threads 1 --quiet {dir}/edges.jsonl
    Then the exit code is 0
    And stdout contains "refused"
    And stderr does not contain "Embedded"

  Scenario: the model directory comes from the environment
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log
    Then the exit code is 0
    And stdout contains "database connection refused"

  Scenario: repeated lines stay in input order
    Given a file "app.log" with:
      """
      database connection refused
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" -k 2 {dir}/app.log
    Then the exit code is 0
    And stdout contains "line 1:"
    And stdout contains "line 2:"
    And lines that share text share a score
    And stdout does not contain "occurrences"

  Scenario: json rows report how many lines share the text
    Given a file "app.log" with:
      """
      database connection refused
      database connection refused
      sunny beach vacation
      """
    When I run nesso with arguments grep "database connection error" --json -k 3 {dir}/app.log
    Then the exit code is 0
    And stdout contains "\"schema_version\":2"
    And stdout contains "\"occurrences\":2"
    And stdout contains "\"occurrences\":1"
    And stdout contains "\"kind\":\"line\""
    And lines that share text share a score
    And stderr is empty

  Scenario: repeated stdin lines share one json occurrence count
    Given stdin is:
      """
      database connection refused
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" --json -k 2 -
    Then the exit code is 0
    And stdout contains "\"source\":\"-\""
    And stdout contains "\"occurrences\":2"
    And stdout contains "\"schema_version\":2"

  Scenario: a line's dense score does not depend on the lines embedded with it
    Given stdin is:
      """
      database connection refused
      node 1 reported upstream replica timeout
      node 2 reported upstream replica timeout upstream replica timeout
      node 3 reported upstream replica timeout upstream replica timeout upstream replica timeout
      node 4 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 5 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 6 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 7 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 8 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 9 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 10 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 11 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 12 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 13 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 14 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 15 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 16 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 17 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 18 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 19 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 20 reported
      node 21 reported upstream replica timeout
      node 22 reported upstream replica timeout upstream replica timeout
      node 23 reported upstream replica timeout upstream replica timeout upstream replica timeout
      node 24 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 25 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 26 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 27 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 28 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 29 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 30 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 31 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 32 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 33 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 34 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 35 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 36 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 37 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 38 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      node 39 reported upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout upstream replica timeout
      """
    When I run nesso with arguments grep "database connection refused" --mode dense --json -k 1 -
    Then the exit code is 0
    And stdout contains "\"line\":1,"
    Given stdin is:
      """
      database connection refused
      """
    Then running nesso with arguments grep "database connection refused" --mode dense --json -k 1 - prints the same stdout

  Scenario: lines that differ only by an id share a score
    Given a file "blocks.log" with:
      """
      PacketResponder 1 for block blk_38865049064139660 terminating
      PacketResponder 0 for block blk_-6952295868487656571 terminating
      """
    When I run nesso with arguments grep "block terminating" --mode dense -k 2 {dir}/blocks.log
    Then the exit code is 0
    And stdout contains "blk_38865049064139660"
    And stdout contains "blk_-6952295868487656571"
    And lines that differ only by an id share a score
    And stdout does not contain "occurrences"

  Scenario: json rows count masked id groups
    Given a file "blocks.log" with:
      """
      PacketResponder 1 for block blk_38865049064139660 terminating
      PacketResponder 0 for block blk_-6952295868487656571 terminating
      sunny beach vacation
      """
    When I run nesso with arguments grep "block terminating" --mode dense --json -k 3 {dir}/blocks.log
    Then the exit code is 0
    And stdout contains "\"schema_version\":2"
    And stdout contains "\"occurrences\":2"
    And stdout contains "\"occurrences\":1"
    And stdout contains "blk_38865049064139660"
    And stdout contains "blk_-6952295868487656571"
    And stdout contains "sunny beach vacation"
    And lines that differ only by an id share a score
    And stderr is empty

  # JSON Lines contract. Separate from the scenarios above so a later rebase stays local.

  Scenario: json lines for one file keep key order and repeat
    Given a file "app.log" with:
      """
      database connection refused
      payment timeout after 30s
      """
    When I run nesso with arguments grep "database connection error" --json -k 2 {dir}/app.log
    Then the exit code is 0
    And stdout contains "\"source\":\"{dir}/app.log\""
    And stdout contains "\"kind\":\"line\""
    And every stdout line is a JSON match
    And running nesso again prints the same stdout
    And stdout does not contain "the AMX guard is not in effect"
    And stderr is empty
    And stderr does not contain "the AMX guard is not in effect"

  Scenario: json lines name each file
    Given a file "app.log" with:
      """
      database connection refused
      """
    And a file "other.log" with:
      """
      unrelated noise
      """
    When I run nesso with arguments grep "database connection error" --json -k 2 {dir}/app.log {dir}/other.log
    Then the exit code is 0
    And stdout contains "\"source\":\"{dir}/app.log\""
    And stdout contains "\"source\":\"{dir}/other.log\""
    And every stdout line is a JSON match

  Scenario: json lines read stdin
    Given stdin is:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" --json -
    Then the exit code is 0
    And stdout contains "\"source\":\"-\""
    And stdout contains "\"kind\":\"line\""
    And every stdout line is a JSON match

  Scenario: json lines mark an array element
    Given a file "rows.json" with:
      """
      [{"message":"first entry"},{"message":"second entry"}]
      """
    When I run nesso with arguments grep "second entry" --json {dir}/rows.json
    Then the exit code is 0
    And stdout contains "\"kind\":\"element\""
    And stdout contains "\"line\":2"
    And stdout contains "second entry"
    And every stdout line is a JSON match

  Scenario: json lines stop at the result limit
    Given a file "app.log" with:
      """
      database connection refused
      payment timeout after 30s
      disk is nearly full
      """
    When I run nesso with arguments grep "database connection error" --json -k 1 {dir}/app.log
    Then the exit code is 0
    And stdout contains "\"rank\":1"
    And stdout does not contain "\"rank\":2"
    And every stdout line is a JSON match

  Scenario: --level keeps the lines of that level, ignoring ASCII case
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb
      2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc
      2026-11-23T10:00:03Z node3 4414 error disk failing on sdd
      """
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 5 --level ERROR
    Then the exit code is 0
    And stdout contains "disk full on sda"
    And stdout contains "disk failing on sdd"
    And stdout does not contain "disk slow on sdb"
    And stdout does not contain "disk ok on sdc"
    And stderr contains "Filters kept 2 of 4 lines."
    And running nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 5 --level ERROR --threads 4 prints the same stdout

  Scenario: a repeated flag is a list of alternatives and --flag=value works
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb
      2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc
      2026-11-23T10:00:03Z node3 4414 error disk failing on sdd
      """
    When I run nesso with arguments grep "disk" --mode lexical -k 5 --level error --level=warn {dir}/app.log
    Then the exit code is 0
    And stdout contains "disk full on sda"
    And stdout contains "disk slow on sdb"
    And stdout contains "disk failing on sdd"
    And stdout does not contain "disk ok on sdc"
    And stderr contains "Filters kept 3 of 4 lines."

  Scenario: a filter before the files takes one value
    Given a file "a.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      """
    And a file "b.log" with:
      """
      2026-11-23T10:00:01Z node2 4412 ERROR disk full on sdb
      """
    When I run nesso with arguments grep "disk" --mode lexical --level error {dir}/a.log {dir}/b.log
    Then the exit code is 0
    And stdout contains "a.log:line 1:"
    And stdout contains "b.log:line 1:"
    And stderr contains "Filters kept 2 of 2 lines."

  Scenario: different flags must all match, and a host matches byte for byte
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb
      2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc
      2026-11-23T10:00:03Z node3 4414 error disk failing on sdd
      """
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 5 --host node1 --level info
    Then the exit code is 0
    And stdout contains "disk ok on sdc"
    And stdout does not contain "disk full on sda"
    And stderr contains "Filters kept 1 of 4 lines."
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 5 --host NODE1
    Then the exit code is 1
    And stdout is empty
    And stderr contains "Filters kept 0 of 4 lines."

  Scenario: a line without the filtered field is left out
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      disk without any header
      """
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 5 --level error
    Then the exit code is 0
    And stdout contains "disk full on sda"
    And stdout does not contain "without any header"
    And stderr contains "Filters kept 1 of 2 lines."
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 5 --service checkout
    Then the exit code is 1
    And stderr contains "Filters kept 0 of 2 lines."

  Scenario: -k counts the lines that pass, not the top hits
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 INFO disk disk disk disk fine
      2026-11-23T10:00:01Z node1 4412 INFO disk disk disk fine
      2026-11-23T10:00:02Z node1 4413 ERROR disk problem
      2026-11-23T10:00:03Z node1 4414 ERROR disk trouble
      """
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical -k 2 --level error --json
    Then the exit code is 0
    And stdout line count is 2
    And stdout contains "disk problem"
    And stdout contains "disk trouble"
    And every stdout line is a JSON match

  Scenario: --group filters before it groups
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR job 1 failed
      2026-11-23T10:00:01Z node1 4412 ERROR job 2 failed
      2026-11-23T10:00:02Z node1 4413 WARN job 3 failed
      """
    When I run nesso with arguments grep "job failed" {dir}/app.log --mode lexical --group --level error --json
    Then the exit code is 0
    And stdout line count is 1
    And stdout contains "\"occurrences\":2"
    And stderr contains "Filters kept 2 of 3 lines."

  Scenario: JSON records are filtered on their host and level
    Given a file "events.jsonl" with:
      """
      {"message":"disk full","host":"h1","level":"error"}
      {"message":"disk slow","host":"h2","level":"warn"}
      {"message":"disk ok"}
      """
    When I run nesso with arguments grep "disk" {dir}/events.jsonl --mode lexical -k 5 --level error --host h1
    Then the exit code is 0
    And stdout contains "disk full"
    And stdout does not contain "disk slow"
    And stderr contains "Filters kept 1 of 3 lines."
    When I run nesso with arguments grep "disk" {dir}/events.jsonl --mode lexical -k 5 --level warn --level error
    Then the exit code is 0
    And stdout contains "disk full"
    And stdout contains "disk slow"
    And stdout does not contain "disk ok"
    And stderr contains "Filters kept 2 of 3 lines."

  Scenario: OpenTelemetry records are filtered on service, host, and level
    Given a file "otel-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}},{"key":"host.name","value":{"stringValue":"web-1"}}]},"scopeLogs":[{"logRecords":[{"severityText":"ERROR","body":{"stringValue":"database connection refused"}},{"severityText":"INFO","body":{"stringValue":"retry scheduled"}}]}]}]}
      """
    And a file "otel-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}},{"key":"host.name","value":{"stringValue":"web-2"}}]},"scopeLogs":[{"logRecords":[{"severityText":"error","body":{"stringValue":"upstream connection refused"}}]}]}]}
      """
    When I run nesso with arguments grep "connection" {dir}/otel-a.jsonl {dir}/otel-b.jsonl --mode lexical -k 5 --service checkout --level error
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout does not contain "upstream connection refused"
    And stdout does not contain "retry scheduled"
    And stderr contains "Filters kept 1 of 3 lines."
    When I run nesso with arguments grep "connection" {dir}/otel-a.jsonl {dir}/otel-b.jsonl --mode lexical -k 5 --host web-2
    Then the exit code is 0
    And stdout contains "upstream connection refused"
    And stdout does not contain "database connection refused"
    When I run nesso with arguments grep "connection" {dir}/otel-a.jsonl {dir}/otel-b.jsonl --mode lexical -k 5 --service Checkout
    Then the exit code is 1
    And stdout is empty

  Scenario: an identifier query with a filter stays lexical and loads no model
    Given a directory "empty-models"
    And the environment variable "NESSO_MODEL_DIR" is "empty-models"
    And a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR request 7f9c2a1e-3b4d-4c5e-8f60-123456789abc failed
      2026-11-23T10:00:01Z node2 4412 WARN request 7f9c2a1e-3b4d-4c5e-8f60-123456789abc retried
      """
    When I run nesso with arguments grep "7f9c2a1e-3b4d-4c5e-8f60-123456789abc" {dir}/app.log --json --level warn
    Then the exit code is 0
    And stdout contains "retried"
    And stdout does not contain "failed"
    And stdout contains "\"mode\":\"lexical\""

  Scenario: forced lexical mode loads no model when a line has a BM25 hit
    Given a directory "empty-models"
    And the environment variable "NESSO_MODEL_DIR" is "empty-models"
    And a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 INFO backup finished
      """
    When I run nesso with arguments grep "disk full" {dir}/app.log --mode lexical --json
    Then the exit code is 0
    And stdout contains "disk full on sda"
    And stdout contains "\"mode\":\"lexical\""
    And stdout does not contain "backup finished"
    When I run nesso with arguments grep "printer jammed" {dir}/app.log --mode lexical
    Then the exit code is 2
    And stderr contains "could not load the model"

  Scenario: --trace follows from the filtered hits and does not filter the trace
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}}]}]}]}
      """
    When I run nesso with arguments grep "payment timeout" {dir}/svc-a.jsonl {dir}/svc-b.jsonl --mode lexical --service checkout --trace
    Then the exit code is 0
    And stdout contains "gateway received charge"
    And stdout contains "payment timeout waiting for the bank"
    And stderr contains "Filters kept 2 of 3 lines."

  Scenario: an empty filter value is a usage error, and overview takes no filters
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      """
    When I run nesso with arguments grep "disk" {dir}/app.log --level ""
    Then the exit code is 2
    And stdout is empty
    When I run nesso with arguments grep "disk" {dir}/app.log --host ""
    Then the exit code is 2
    When I run nesso with arguments overview {dir}/app.log --level error
    Then the exit code is 2
    And stdout is empty

  Scenario: input with no indexable line keeps its own error under a filter
    Given an empty file "blank.log"
    When I run nesso with arguments grep "disk" {dir}/blank.log --level error
    Then the exit code is 1
    And stderr does not contain "Filters kept"

  Scenario: without a filter stderr has no filter summary
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      """
    When I run nesso with arguments grep "disk" {dir}/app.log --mode lexical
    Then the exit code is 0
    And stderr does not contain "Filters"

  Scenario: grep and search --json rows keep their bytes
    Given a file "app.log" with:
      """
      disk sda is healthy
      payment timeout on node 1
      payment declined for user 42
      payment timeout waiting for the bank
      """
    When I run nesso with arguments grep "payment timeout" {dir}/app.log --mode lexical --json -k 2
    Then the exit code is 0
    And stdout is:
      """
      {"schema_version":2,"rank":1,"source":"{dir}/app.log","kind":"line","line":2,"score":1.0498221,"text":"payment timeout on node 1","occurrences":1,"mode":"lexical","dense":null,"lexical":1.0498221}
      {"schema_version":2,"rank":2,"source":"{dir}/app.log","kind":"line","line":4,"score":0.96313953,"text":"payment timeout waiting for the bank","occurrences":1,"mode":"lexical","dense":null,"lexical":0.96313953}
      """
    When I run nesso with arguments index -o {dir}/corpus.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments search "payment timeout" -i {dir}/corpus.nesso --mode lexical --json -k 2
    Then the exit code is 0
    And stdout is:
      """
      {"schema_version":2,"rank":1,"source":"{dir}/app.log","kind":"line","line":2,"score":1.0498221,"text":"payment timeout on node 1","occurrences":1,"mode":"lexical","dense":null,"lexical":1.0498221}
      {"schema_version":2,"rank":2,"source":"{dir}/app.log","kind":"line","line":4,"score":0.96313953,"text":"payment timeout waiting for the bank","occurrences":1,"mode":"lexical","dense":null,"lexical":0.96313953}
      """
