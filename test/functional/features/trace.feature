Feature: OpenTelemetry fields and traces
  grep and search read OpenTelemetry fields and list every line of a trace.

  Scenario: mapped fields are searchable by their dotted names
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
      """
    When I run nesso with arguments grep "service.name" {dir}/svc-a.jsonl {dir}/svc-b.jsonl --mode lexical -k 1 --json
    Then the exit code is 0
    And stdout contains ""trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","span_id":"00f067aa0ba902b7""
    When I run nesso with arguments grep "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" {dir}/svc-a.jsonl {dir}/svc-b.jsonl --mode lexical
    Then the exit code is 0
    And stdout contains "inventory reserved"
    And stdout does not contain "checkout started"

  Scenario: grep follows a trace across two services
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
      """
    When I run nesso with arguments grep "payment timeout" {dir}/svc-a.jsonl {dir}/svc-b.jsonl --mode lexical --trace
    Then the exit code is 0
    And stdout is:
      """
      trace 4bf92f3577b34da6a3ce929d0e0e4736 (rank 1):
      {dir}/svc-a.jsonl:element 1: checkout started
      {dir}/svc-b.jsonl:element 1: gateway received charge
      {dir}/svc-a.jsonl:element 2: payment timeout waiting for the bank
      """
    And stderr contains "Followed trace 4bf92f3577b34da6a3ce929d0e0e4736: 3 lines in 2 sources; 1 line without a trace_id was not considered."
    And running nesso with arguments grep "payment timeout" {dir}/svc-a.jsonl {dir}/svc-b.jsonl --mode lexical --threads 4 --trace=1 prints the same stdout

  Scenario: search follows a trace across two indexed services
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
      """
    When I run nesso with arguments index -o {dir}/t.nesso {dir}/svc-a.jsonl {dir}/svc-b.jsonl
    Then the exit code is 0
    When I run nesso with arguments search "payment timeout" -i {dir}/t.nesso --mode lexical --trace
    Then the exit code is 0
    And stdout is:
      """
      trace 4bf92f3577b34da6a3ce929d0e0e4736 (rank 1):
      {dir}/svc-a.jsonl:element 1: checkout started
      {dir}/svc-b.jsonl:element 1: gateway received charge
      {dir}/svc-a.jsonl:element 2: payment timeout waiting for the bank
      """
    And stderr contains "1 line without a trace_id was not considered."
    When I run nesso with arguments search "payment timeout" -i {dir}/t.nesso --mode lexical -k 1 --json
    Then stdout contains ""trace_id":"4bf92f3577b34da6a3ce929d0e0e4736""
    When I run nesso with arguments search "payment timeout" -i {dir}/t.nesso --mode dense --trace --json
    Then the exit code is 0
    And stdout contains ""record":"trace_line""

  Scenario: lines of a source that cannot be re-read are listed as unverified
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
      """
    When I run nesso with arguments index -o {dir}/t.nesso {dir}/svc-a.jsonl {dir}/svc-b.jsonl
    And the file "svc-b.jsonl" is removed
    And I run nesso with arguments search "payment timeout" -i {dir}/t.nesso --mode lexical --trace
    Then the exit code is 0
    And stdout contains "gateway received charge"
    And stderr contains "1 line in it unverified"
    When I run nesso with arguments search "gateway received" -i {dir}/t.nesso --mode lexical --trace
    Then the exit code is 1
    And stderr contains "its trace_id cannot be read"

  Scenario: several hits are followed, and a hit without a trace id is named
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
      """
    When I run nesso with arguments grep "payment checkout" {dir}/svc-a.jsonl --mode lexical --trace=2
    Then the exit code is 0
    And stdout contains "(rank 1):"
    And stdout does not contain "(rank 2):"
    When I run nesso with arguments grep "heartbeat" {dir}/svc-a.jsonl --mode lexical --trace
    Then the exit code is 1
    And stdout is empty
    And stderr contains "Hit at rank 1 has no trace_id."

  Scenario: plain lines have no ids and no trace
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database" {dir}/app.log --mode lexical --json
    Then the exit code is 0
    And stdout does not contain "trace_id"
    When I run nesso with arguments grep "database" {dir}/app.log --mode lexical --trace
    Then the exit code is 1

  Scenario: --trace rejects options it cannot combine with
    Given a file "app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database" --trace {dir}/app.log
    Then the exit code is 2
    When I run nesso with arguments grep "database" {dir}/app.log --trace=0
    Then the exit code is 2
    And stderr contains "hit count from 1 to 1000"
    When I run nesso with arguments grep "database" {dir}/app.log --trace -k 3
    Then the exit code is 2
    When I run nesso with arguments grep "database" {dir}/app.log --trace --group
    Then the exit code is 2
    When I run nesso with arguments grep "database" {dir}/app.log --trace --provisional
    Then the exit code is 2
    And stderr contains "--trace excludes --provisional"
