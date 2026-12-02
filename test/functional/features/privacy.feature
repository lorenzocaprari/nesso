Feature: privacy mode
  `--privacy` on grep, search, and overview prints masked templates instead of variable values.
  `--reveal-values` prints the values after all. Without `--privacy`, output is unchanged.

  Background:
    Given a file "app.log" with:
      """
      2026-12-02T10:00:00Z dn228 sshd[4242]: accepted login for alice@example.org from 10.0.0.7 session 123e4567-e89b-12d3-a456-426614174000
      2026-12-02T10:00:05Z dn229 sshd[4243]: accepted login for bob@example.org from 10.0.0.8 session 223e4567-e89b-12d3-a456-426614174001
      disk sda is healthy
      """

  Scenario: overview prints the template, not the first line, and keeps the counts
    When I run nesso with arguments overview {dir}/app.log --privacy
    Then the exit code is 0
    And stdout is:
      """
      {dir}/app.log:line 3 (1): disk sda is healthy
      {dir}/app.log:line 2 (1): <*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
      {dir}/app.log:line 1 (1): <*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
      """
    And stderr contains "Listed 3 of 3 event types in 3 lines."
    And stdout does not contain "dn228"
    And stdout does not contain "10.0.0.7"
    And stdout does not contain "123e4567-e89b-12d3-a456-426614174000"
    And stdout does not contain "alice"
    And stdout does not contain "example.org"
    And stdout does not contain "2026-12-02"
    And stderr does not contain "dn228"
    And running nesso again prints the same stdout

  Scenario: overview --json masks text and key and keeps schema_version 2
    When I run nesso with arguments overview {dir}/app.log --privacy --json -k 1 --by new
    Then the exit code is 0
    And stdout is:
      """
      {"schema_version":2,"record":"event_type","rank":1,"count":1,"source":"{dir}/app.log","kind":"line","line":3,"text":"disk sda is healthy","key":"disk sda is healthy","first_seen":3,"last_seen":3,"lines":3,"types":3}
      """
    When I run nesso with arguments overview {dir}/app.log --privacy --json
    Then the exit code is 0
    And stdout contains ""text":"<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>","key":"<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>""
    And stdout does not contain "10.0.0.8"
    And stdout does not contain "bob"
    And stdout does not contain "dn229"
    And stdout does not contain "223e4567"

  Scenario: overview without --privacy, and with --reveal-values, prints the first line as before
    When I run nesso with arguments overview {dir}/app.log
    Then the exit code is 0
    And stdout contains "{dir}/app.log:line 1 (1): 2026-12-02T10:00:00Z dn228 sshd[4242]: accepted login for alice@example.org from 10.0.0.7 session 123e4567-e89b-12d3-a456-426614174000"
    And running nesso with arguments overview {dir}/app.log --privacy --reveal-values prints the same stdout
    When I run nesso with arguments overview {dir}/app.log --json
    Then the exit code is 0
    And running nesso with arguments overview {dir}/app.log --json --privacy --reveal-values prints the same stdout

  Scenario Outline: --reveal-values without --privacy is a usage error
    When I run nesso with arguments <command> --reveal-values
    Then the exit code is 2
    And stdout is empty
    And stderr contains "--reveal-values requires --privacy"

    Examples:
      | command                                   |
      | overview {dir}/app.log                    |
      | grep "accepted login" {dir}/app.log       |
      | search "accepted login" -i {dir}/app.log  |

  Scenario: grep masks text and json rows, with and without --group
    When I run nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --privacy
    Then the exit code is 0
    And stdout contains "line 1: "
    And stdout contains "accepted login for <*> from <*> session <*>"
    And stdout does not contain "dn228"
    And stdout does not contain "10.0.0.7"
    And stdout does not contain "123e4567"
    And stdout does not contain "alice"
    And stdout does not contain "example.org"
    When I run nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --privacy --json
    Then the exit code is 0
    And every stdout line is a JSON match
    And stdout contains ""text":"<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>""
    And stdout does not contain "10.0.0.8"
    And stdout does not contain "bob"
    And running nesso again prints the same stdout
    When I run nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --privacy --group
    Then the exit code is 0
    And stdout contains "line 1 (1): "
    And stdout does not contain "dn228"
    And stdout does not contain "alice@example.org"
    When I run nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --privacy --group --json
    Then the exit code is 0
    And stdout contains ""occurrences":1"
    And stdout does not contain "10.0.0.7"
    And stdout does not contain "dn229"

  Scenario: grep with --reveal-values prints the bytes of grep without --privacy
    When I run nesso with arguments grep "accepted login" {dir}/app.log --mode lexical
    Then the exit code is 0
    And stdout contains "alice@example.org from 10.0.0.7"
    And running nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --privacy --reveal-values prints the same stdout
    When I run nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --group --json
    Then the exit code is 0
    And running nesso with arguments grep "accepted login" {dir}/app.log --mode lexical --group --json --privacy --reveal-values prints the same stdout

  Scenario: search masks the rows of a corpus
    When I run nesso with arguments index -o {dir}/app.nesso {dir}/app.log
    Then the exit code is 0
    When I run nesso with arguments search "accepted login" -i {dir}/app.nesso --mode lexical --privacy --json
    Then the exit code is 0
    And every stdout line is a JSON match
    And stdout contains "accepted login for <*> from <*> session <*>"
    And stdout does not contain "dn228"
    And stdout does not contain "10.0.0.7"
    And stdout does not contain "123e4567"
    And stdout does not contain "alice"
    When I run nesso with arguments search "accepted login" -i {dir}/app.nesso --mode lexical --privacy --group
    Then the exit code is 0
    And stdout does not contain "bob@example.org"
    And stdout does not contain "10.0.0.8"
    When I run nesso with arguments search "accepted login" -i {dir}/app.nesso --mode lexical
    Then the exit code is 0
    And running nesso with arguments search "accepted login" -i {dir}/app.nesso --mode lexical --privacy --reveal-values prints the same stdout

  Scenario: a followed trace is named by its number and its rows have no ids
    Given a file "svc.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started for alice@example.org"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for 10.1.2.3"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    When I run nesso with arguments grep "payment timeout" {dir}/svc.jsonl --mode lexical --trace --privacy
    Then the exit code is 0
    And stdout is:
      """
      trace 1 (rank 1):
      element 1: checkout started for <*>
      element 2: payment timeout waiting for <*>
      """
    And stderr contains "Followed trace 1: 2 lines in 1 source; 1 line without a trace_id was not considered."
    And stderr does not contain "4bf92f3577b34da6a3ce929d0e0e4736"
    When I run nesso with arguments grep "payment timeout" {dir}/svc.jsonl --mode lexical --trace --privacy --json
    Then the exit code is 0
    And stdout is:
      """
      {"schema_version":2,"record":"trace_line","trace":1,"rank":1,"position":1,"source":"{dir}/svc.jsonl","kind":"element","line":1,"text":"checkout started for <*>"}
      {"schema_version":2,"record":"trace_line","trace":1,"rank":1,"position":2,"source":"{dir}/svc.jsonl","kind":"element","line":2,"text":"payment timeout waiting for <*>"}
      """
    When I run nesso with arguments grep "payment timeout" {dir}/svc.jsonl --mode lexical --privacy --json
    Then the exit code is 0
    And stdout does not contain "trace_id"
    And stdout does not contain "span_id"
    And stdout does not contain "4bf92f3577b34da6a3ce929d0e0e4736"
    When I run nesso with arguments grep "payment timeout" {dir}/svc.jsonl --mode lexical --trace --json
    Then the exit code is 0
    And stdout contains ""trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","span_id":"00f067aa0ba902b7""
    And running nesso with arguments grep "payment timeout" {dir}/svc.jsonl --mode lexical --trace --json --privacy --reveal-values prints the same stdout

  Scenario: input with no kept line still exits 1 in privacy mode
    Given a file "blank.log" with:
      """

      """
    When I run nesso with arguments overview {dir}/blank.log --privacy
    Then the exit code is 1
    And stdout is empty
    When I run nesso with arguments grep "anything" {dir}/blank.log --privacy
    Then the exit code is 1
    And stdout is empty
