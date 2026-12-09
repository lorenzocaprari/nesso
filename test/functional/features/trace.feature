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
    When I run nesso with arguments grep "service.name" {dir}/svc-a.jsonl {dir}/svc-b.jsonl --mode lexical -k 5 --json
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

  Scenario: search follows a trace id on a flat JSON line indexed by body
    Given a file "flat.jsonl" with:
      """
      {"body":"payment timeout waiting for the bank","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","span_id":"00f067aa0ba902b7","severity":"ERROR","service":"checkout"}
      {"body":"gateway received charge","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","severity":"INFO","service":"gateway"}
      {"body":"inventory reserved","trace_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","severity":"INFO","service":"inventory"}
      {"body":"heartbeat ok","severity":"INFO","service":"checkout"}
      """
    When I run nesso with arguments index -o {dir}/flat.nesso --json-field body {dir}/flat.jsonl
    Then the exit code is 0
    When I run nesso with arguments search "payment timeout" -i {dir}/flat.nesso --mode lexical --trace
    Then the exit code is 0
    And stdout contains "payment timeout waiting for the bank"
    And stdout contains "gateway received charge"
    And stdout does not contain "inventory reserved"
    And stdout does not contain "heartbeat ok"
    And stderr contains "Followed trace 4bf92f3577b34da6a3ce929d0e0e4736"
    And stderr does not contain "has no trace_id"
    When I run nesso with arguments grep "payment timeout" {dir}/flat.jsonl --json-field body --mode lexical --service checkout --level error
    Then the exit code is 0
    And stdout contains "payment timeout waiting for the bank"
    And stdout does not contain "gateway received charge"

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
    When I run nesso with arguments grep "database" {dir}/app.log --trace {dir}/app.log
    Then the exit code is 2
    And stderr contains "hit count from 1 to 1000"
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

  Scenario: untimed lines follow the timed ones
    Given a file "plain.jsonl" with:
      """
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"traceId":"4bf92f3577b34da6a3ce929d0e0e4736","body":{"stringValue":"untimed retry"}}]}]}]}
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"traceId":"4bf92f3577b34da6a3ce929d0e0e4736","body":{"stringValue":"untimed give up"}}]}]}]}
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","body":{"stringValue":"payment timeout"}}]}]}]}
      """
    When I run nesso with arguments index -o {dir}/u.nesso {dir}/plain.jsonl
    Then the exit code is 0
    When I run nesso with arguments search "payment timeout" -i {dir}/u.nesso --mode lexical --trace
    Then the exit code is 0
    And stderr contains "2 lines in it without a timestamp"
    And stderr contains "0 lines without a trace_id were not considered."

  Scenario: lines read from stdin are stored, and so unverified
    Given stdin is:
      """
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","body":{"stringValue":"checkout started"}}]}]}]}
      """
    And a file "gateway.jsonl" with:
      """
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","body":{"stringValue":"gateway received charge"}}]}]}]}
      """
    When I run nesso with arguments index -o {dir}/s.nesso - {dir}/gateway.jsonl
    Then the exit code is 0
    When I run nesso with arguments search "gateway received" -i {dir}/s.nesso --mode lexical --trace
    Then the exit code is 0
    And stdout contains "checkout started"
    And stderr contains "unverified"

  Scenario: dense, hybrid, and grouped rows carry the ids
    Given a file "svc.jsonl" with:
      """
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","body":{"stringValue":"payment timeout"}}]}]}]}
      """
    When I run nesso with arguments grep "payment problem" {dir}/svc.jsonl --mode dense --json
    Then stdout contains ""trace_id":"4bf92f3577b34da6a3ce929d0e0e4736""
    When I run nesso with arguments grep "payment problem" {dir}/svc.jsonl --mode hybrid --group --json
    Then stdout contains ""trace_id":"4bf92f3577b34da6a3ce929d0e0e4736""
    When I run nesso with arguments grep "payment problem" {dir}/svc.jsonl --mode dense --trace
    Then the exit code is 0
    And stderr contains "1 line in 1 source"

  Scenario: a gzip export is read again to follow its trace
    Given a file "otel.jsonl.gz" with hex:
      """
      1f8b08000000000002ffadcdb10e82301080e1dda7203733548a10780313e360a28b7128ed8104e891f648248477b7ea
      e0e06a6efa93bbfb1670e869721a0fd47828af0b784de3b77a6a4ea8c9994f723be0d9b68fa3b204256c858018d8298d
      7b133aadea22a9e52ecf2b991a9529a9b1480a2350609acb2c2c5764662803c3aeb5cd45f51386437d47ddd1c49167e5
      180dac6bfca325ffd246350f68397afd0f68c06eefd93c0148bfbc8c0f010000
      """
    When I run nesso with arguments index -o {dir}/z.nesso {dir}/otel.jsonl.gz
    Then the exit code is 0
    When I run nesso with arguments search "payment timeout" -i {dir}/z.nesso --mode lexical --trace
    Then the exit code is 0
    And stdout contains "checkout started"
    And stderr contains "2 lines in 1 source"
    And stderr does not contain "unverified"
