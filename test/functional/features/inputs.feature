Feature: directory and gzip input
  grep and index read a directory in path order, gzip streams, and export formats.

  Scenario: a directory is searched and indexed
    Given a file "logs/app.log" with:
      """
      database connection refused
      """
    When I run nesso with arguments grep "database connection error" {dir}/logs
    Then the exit code is 0
    And stdout contains "database connection refused"
    When I run nesso with arguments index -o {dir}/logs.nesso {dir}/logs
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" -i {dir}/logs.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr does not contain "Warning"

  Scenario: nested directories are read
    Given a file "tree/outer.log" with:
      """
      database connection refused
      """
    And a file "tree/deep/inner.log" with:
      """
      payment timeout waiting for the database
      """
    When I run nesso with arguments grep "database" {dir}/tree
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "payment timeout waiting for the database"
    And stdout contains "{dir}/tree/outer.log"
    And stdout contains "{dir}/tree/deep/inner.log"

  Scenario: a gzip log is read
    Given a file "app.log.gz" with hex:
      """
      1f8b0800f722f26a02ff4b492c494c4a2c4e5548cecfcb4b4d2ec9cccf53284a4d2b2d4e4de10200e756bf4f1c000000
      """
    When I run nesso with arguments grep "database connection error" {dir}/app.log.gz
    Then the exit code is 0
    And stdout contains "database connection refused"
    When I run nesso with arguments index -o {dir}/gzip.nesso {dir}/app.log.gz
    Then the exit code is 0
    When I run nesso with arguments search "database connection error" -i {dir}/gzip.nesso
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stderr does not contain "Warning"

  Scenario: a directory mixes a plain log and a gzip log
    Given a file "mix/plain.log" with:
      """
      disk is nearly full
      """
    And a file "mix/app.log.gz" with hex:
      """
      1f8b0800f722f26a02ff4b492c494c4a2c4e5548cecfcb4b4d2ec9cccf53284a4d2b2d4e4de10200e756bf4f1c000000
      """
    When I run nesso with arguments grep "database connection error" {dir}/mix
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "disk is nearly full"

  Scenario: a corrupt gzip file is rejected
    Given a file "bad.gz" with hex:
      """
      1f8b0800
      """
    When I run nesso with arguments grep "database connection error" {dir}/bad.gz
    Then the exit code is 2
    And stderr contains "Error: failed to parse"
    And stderr contains "the gzip stream is truncated or corrupt"
    And stderr contains "bad.gz"
    When I run nesso with arguments index -o {dir}/bad.nesso {dir}/bad.gz
    Then the exit code is 2
    And stderr contains "Error: failed to parse"
    And stderr contains "the gzip stream is truncated or corrupt"
    And stderr contains "bad.gz"

  Scenario: Docker and CRI logs print the message the container wrote
    Given a file "abc-json.log" with:
      """
      {"log":"database connection refused\n","stream":"stderr","time":"2026-01-02T03:04:05.000000001Z"}
      """
    And a file "0.log" with:
      """
      2026-01-02T03:04:05.000000001Z stderr F payment timeout waiting for the database
      """
    When I run nesso with arguments grep "database" {dir}/abc-json.log {dir}/0.log
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "payment timeout waiting for the database"
    And stdout does not contain "stderr"

  Scenario: an OpenTelemetry export is indexed one log record per element
    Given a file "otel.jsonl" with:
      """
      {"resourceLogs":[{"scopeLogs":[{"logRecords":[{"body":{"stringValue":"retry scheduled"}},{"body":{"stringValue":"database connection refused"}}]}]}]}
      """
    When I run nesso with arguments index -o {dir}/otel.nesso {dir}/otel.jsonl
    Then the exit code is 0
    When I run nesso with arguments search "database connection refused" -i {dir}/otel.nesso -k 1
    Then the exit code is 0
    And stdout contains "element 2:"
    And stdout contains "database connection refused"
    And stdout does not contain "resourceLogs"
    And stderr does not contain "Warning"

  Scenario: a journald export with a binary field is read from stdin
    Given stdin is hex:
      """
      5f53595354454d445f554e49543d6170702e736572766963650a5f5f435552534f523d733d6162633b693d310a5f5f52
      45414c54494d455f54494d455354414d503d313730303030303030303030303030300a4d4553534147450a2c00000000
      000000646174616261736520636f6e6e656374696f6e20726566757365640a6166746572203320617474656d7074730a
      434f524544554d500a03000000000000000001020a0a5f5f435552534f523d733d6162633b693d320a4d455353414745
      3d7265747279207363686564756c65640a0a
      """
    When I run nesso with arguments grep "database connection refused" -
    Then the exit code is 0
    And stdout contains "database connection refused"
    And stdout contains "after 3 attempts"
    And stdout does not contain "__CURSOR"
