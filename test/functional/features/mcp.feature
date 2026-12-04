Feature: MCP server over stdio (experimental)
  `nesso mcp` reads JSON-RPC 2.0 lines on stdin and answers one JSON-RPC line per request on stdout.
  It exposes overview, grep, and search as tools. Stdin ending ends the server with exit 0.

  Scenario: mcp is in the help and starts no server for --help
    When I run nesso with arguments --help
    Then the exit code is 0
    And stdout contains "mcp"
    When I run nesso with arguments mcp --help
    Then the exit code is 0
    And stdout contains "Experimental"
    And stdout contains "--model-dir"
    And stdout contains "--threads"
    And stdout contains "--no-privacy"
    And stdout does not contain "jsonrpc"

  Scenario Outline: mcp takes process options only
    When I run nesso with arguments mcp <option>
    Then the exit code is 2
    And stdout is empty

    Examples:
      | option          |
      | app.log         |
      | --json          |
      | --mode dense    |
      | -k 3            |
      | -i corpus.nesso |
      | --threads 0     |
      | --privacy       |
      | --reveal-values |

  Scenario: stdin that ends at once ends the server with exit 0
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout is empty
    And stderr is empty

  Scenario: the initialize handshake
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"bdd","version":"1"}}}
      {"jsonrpc":"2.0","method":"notifications/initialized"}
      {"jsonrpc":"2.0","id":2,"method":"ping"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line count is 2
    And stdout line 1 has "id" equal to "1"
    And stdout line 1 has "result.protocolVersion" equal to "2025-11-25"
    And stdout line 1 has "result.serverInfo.name" equal to "nesso"
    And stdout line 1 has "result.capabilities.tools.listChanged" equal to "false"
    And stdout line 2 has "id" equal to "2"
    And stdout line 2 has "result" equal to "{}"
    And stderr is empty

  Scenario: an older protocol version is answered with a supported one
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}
      {"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"2024-11-05"}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 1 has "result.protocolVersion" equal to "2025-06-18"
    And stdout line 2 has "error.code" equal to "-32600"

  Scenario: tools/list names overview, grep, and search as read-only tools
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/list"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.tools.0.name" equal to "overview"
    And stdout line 2 has "result.tools.1.name" equal to "grep"
    And stdout line 2 has "result.tools.2.name" equal to "search"
    And stdout line 2 has "result.tools.0.annotations.readOnlyHint" equal to "true"
    And stdout line 2 has "result.tools.1.inputSchema.required" equal to "[\"query\",\"files\"]"
    And stdout line 2 has "result.tools.2.inputSchema.required" equal to "[\"query\",\"index\"]"
    And stdout line 2 has "result.tools.2.inputSchema.additionalProperties" equal to "false"
    And stdout line 2 has "result.tools.0.inputSchema.properties.privacy.default" equal to "true"
    And stdout line 2 has "result.tools.1.inputSchema.properties.privacy.default" equal to "true"
    And stdout line 2 has "result.tools.2.inputSchema.properties.reveal_values.default" equal to "false"
    And stdout line 2 has "result.tools.0.inputSchema.properties.top_k.default" equal to "10"
    And stdout line 2 has "result.tools.0.inputSchema.properties.max_bytes.default" equal to "8192"
    And stdout line 2 has "result.tools.0.inputSchema.properties.max_bytes.minimum" equal to "512"
    And stdout line 2 has "result.tools.0.inputSchema.properties.max_bytes.maximum" equal to "65536"

  Scenario: tools/list shows the experimental filter arguments of every tool
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/list"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has "result.tools.1.inputSchema.properties.host.oneOf.0.type" equal to "string"
    And stdout line 2 has "result.tools.1.inputSchema.properties.level.oneOf.1.type" equal to "array"
    And stdout line 2 has "result.tools.1.inputSchema.properties.service.oneOf.1.minItems" equal to "1"
    And stdout line 2 has "result.tools.2.inputSchema.properties.host.oneOf.0.type" equal to "string"
    And stdout line 2 has "result.tools.2.inputSchema.properties.level.oneOf.1.items.minLength" equal to "1"
    And stdout line 2 has "result.tools.1.inputSchema.properties.level.description" equal to "Experimental. Only lines whose level is this string, or one of these strings, ignoring ASCII case. No aliases: WARN does not match WARNING. A line without a level is left out."
    And stdout line 2 has "result.tools.0.inputSchema.properties.host.oneOf.0.type" equal to "string"
    And stdout line 2 has "result.tools.0.inputSchema.properties.level.oneOf.1.type" equal to "array"
    And stdout line 2 has "result.tools.0.inputSchema.properties.service.oneOf.1.minItems" equal to "1"

  Scenario: grep takes host, level, and service as a string or an array
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb
      2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"disk","files":["app.log"],"mode":"lexical","level":["error","warn"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"disk","files":["app.log"],"mode":"lexical","host":"node1","level":"info","privacy":false}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"disk","files":["app.log"],"mode":"lexical","host":"NODE1"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 2 content blocks
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 contains "disk ok on sdc"
    And stdout line 4 has "result.isError" equal to "false"
    And stdout line 4 has 1 content blocks
    And stdout line 4 content block 1 is:
      """
      No matches. Filters kept 0 of 3 lines.
      """

  Scenario: search takes the filter arguments, and bad values are error results
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb
      """
    When I run nesso with arguments index -o corpus.nesso app.log
    Then the exit code is 0
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"search","arguments":{"query":"disk","index":"corpus.nesso","mode":"lexical","level":"warn","privacy":false}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"disk","files":["app.log"],"level":""}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"disk","files":["app.log"],"host":7}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"search","arguments":{"query":"disk","index":"corpus.nesso","service":[]}}}
      {"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"query":"disk"}}}
      {"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"service":[]}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 contains "disk slow on sdb"
    And stdout line 3 has "result.isError" equal to "true"
    And stdout line 3 content block 1 is:
      """
      level must be a non-empty string or a non-empty array of them
      """
    And stdout line 4 has "result.isError" equal to "true"
    And stdout line 5 has "result.isError" equal to "true"
    And stdout line 6 has "result.isError" equal to "true"
    And stdout line 6 content block 1 is:
      """
      unknown argument: query
      """
    And stdout line 7 has "result.isError" equal to "true"
    And stdout line 7 content block 1 is:
      """
      service must be a non-empty string or a non-empty array of them
      """

  Scenario: overview runs as a tool without a model
    Given a directory "empty-models"
    And the environment variable "NESSO_MODEL_DIR" is "empty-models"
    And a file "app.log" with:
      """
      disk sda is healthy
      kernel panic on dn228
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"]}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 is:
      """
      {"schema_version":2,"record":"overview","by":"rare","lines":3,"types":2,"rows":[{"rank":1,"count":1,"first_seen":2,"last_seen":2,"source":"app.log","kind":"line","line":2,"text":"kernel panic on <*>"},{"rank":2,"count":2,"first_seen":1,"last_seen":3,"source":"app.log","kind":"line","line":1,"text":"disk sda is healthy"}],"omitted":0,"truncated":false}
      """
    And stderr is empty

  Scenario: overview takes top_k and by
    Given a file "app.log" with:
      """
      disk sda is healthy
      kernel panic on dn228
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"top_k":1,"by":"new"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 is:
      """
      {"schema_version":2,"record":"overview","by":"new","lines":3,"types":2,"rows":[{"rank":1,"count":1,"first_seen":2,"last_seen":2,"source":"app.log","kind":"line","line":2,"text":"kernel panic on <*>"}],"omitted":1,"truncated":false}
      """

  Scenario: overview lists 10 types by default and stays within max_bytes
    Given a file "app.log" with:
      """
      alpha event
      beta event
      gamma event
      delta event
      epsilon event
      zeta event
      eta event
      theta event
      iota event
      kappa event
      lambda event
      mu event
      """
    And a file "wide.log" with:
      """
      first wide line xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx
      second wide line yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"overview","arguments":{"files":["wide.log"],"max_bytes":512}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"overview","arguments":{"files":["wide.log"],"max_bytes":511}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"overview","arguments":{"files":["wide.log"],"max_bytes":65537}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 contains "\"rows\":[{\"rank\":1,\"count\":1,\"first_seen\":12,\"last_seen\":12,\"source\":\"app.log\",\"kind\":\"line\",\"line\":12,\"text\":\"mu event\"}"
    And stdout line 2 content block 1 contains "{\"rank\":10,"
    And stdout line 2 content block 1 does not contain "{\"rank\":11,"
    And stdout line 2 content block 1 contains "\"omitted\":2,\"truncated\":false}"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 contains "\"rows\":[{\"rank\":1,\"count\":1,\"first_seen\":2,\"last_seen\":2,\"source\":\"wide.log\",\"kind\":\"line\",\"line\":2,\"text\":\"second wide line yyy"
    And stdout line 3 content block 1 contains "\"omitted\":1,\"truncated\":true}"
    And stdout line 4 has "result.isError" equal to "true"
    And stdout line 4 content block 1 is:
      """
      max_bytes must be an integer from 512 to 65536
      """
    And stdout line 5 has "result.isError" equal to "true"
    And stdout line 5 content block 1 is:
      """
      max_bytes must be an integer from 512 to 65536
      """

  Scenario: overview takes host, level, and service, and counts only the lines that pass
    Given a file "app.log" with:
      """
      2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda
      2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb
      2026-11-23T10:00:02Z node1 4413 ERROR disk full on sda
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"level":"error","host":["node1","node3"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"level":"fatal"}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"service":"checkout"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 contains "\"lines\":2,\"types\":1,\"rows\":[{\"rank\":1,\"count\":2,\"first_seen\":1,\"last_seen\":2,\"source\":\"app.log\",\"kind\":\"line\",\"line\":1,"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 content block 1 is:
      """
      No matches. Filters kept 0 of 3 lines.
      """
    And stdout line 4 has "result.isError" equal to "false"
    And stdout line 4 content block 1 is:
      """
      No matches. Filters kept 0 of 3 lines.
      """

  Scenario: grep runs as a tool and returns schema_version 2 match rows
    Given a file "app.log" with:
      """
      disk sda is healthy
      payment timeout on node 1
      payment timeout on node 2
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"top_k":2,"mode":"lexical"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 2 content blocks
    And stdout line 2 content block 1 is a schema_version 2 match of rank 1
    And stdout line 2 content block 2 is a schema_version 2 match of rank 2
    And stdout line 2 content block 1 contains "\"source\":\"app.log\""
    And stdout line 2 content block 1 contains "payment timeout on node"
    And stdout line 2 content block 2 contains "payment timeout on node"
    And stdout line 2 content block 1 contains "\"mode\":\"lexical\""

  Scenario: search runs as a tool on a corpus that nesso index wrote
    Given a file "app.log" with:
      """
      disk sda is healthy
      kernel panic on dn228
      payment timeout waiting for the bank
      """
    When I run nesso with arguments index -o corpus.nesso app.log
    Then the exit code is 0
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"search","arguments":{"query":"payment timeout","index":"corpus.nesso","top_k":1,"mode":"lexical"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 is a schema_version 2 match of rank 1
    And stdout line 2 content block 1 contains "\"text\":\"payment timeout waiting for the bank\""

  Scenario: grep with trace returns the lines of the trace
    Given a file "svc-a.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
      """
    And a file "svc-b.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["svc-a.jsonl","svc-b.jsonl"],"mode":"lexical","trace":1}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has 3 content blocks
    And stdout line 2 content block 1 contains "\"record\":\"trace_line\""
    And stdout line 2 content block 1 contains "\"text\":\"checkout started\""
    And stdout line 2 content block 2 contains "\"text\":\"gateway received charge\""
    And stdout line 2 content block 3 contains "\"text\":\"payment timeout waiting for the bank\""

  Scenario: following a trace when no hit has a trace id is a result with a reason
    Given a file "app.log" with:
      """
      disk sda is healthy
      payment timeout on node 1
      """
    When I run nesso with arguments index -o corpus.nesso app.log
    Then the exit code is 0
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical","trace":1}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"search","arguments":{"query":"payment timeout","index":"corpus.nesso","mode":"lexical","trace":1}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 contains "No hit has a trace_id"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 contains "No hit has a trace_id"

  Scenario: a tool that fails is a result with isError, and the server keeps going
    Given a file "app.log" with:
      """
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["missing.log"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"overview","arguments":{"files":["-"]}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"x","files":["app.log"],"mode":"fuzzy"}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"search","arguments":{"query":"x","index":"missing.nesso"}}}
      {"jsonrpc":"2.0","id":6,"method":"ping"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line count is 6
    And stdout line 2 has "result.isError" equal to "true"
    And stdout line 2 has "result.content.0.text" equal to "file does not exist: missing.log"
    And stdout line 3 has "result.isError" equal to "true"
    And stdout line 3 has "result.content.0.text" equal to "files cannot be - : stdin carries the MCP messages"
    And stdout line 4 has "result.isError" equal to "true"
    And stdout line 4 has "result.content.0.text" equal to "mode must be one of: auto, hybrid, dense, lexical"
    And stdout line 5 has "result.isError" equal to "true"
    And stdout line 5 has "result.content.0.text" equal to "index does not exist: missing.nesso"
    And stdout line 6 has "result" equal to "{}"

  Scenario: input with no kept line is an error result with a reason
    Given a file "blank.log" with:
      """

      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["blank.log"]}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has "result.isError" equal to "true"
    And stdout line 2 has 1 content blocks

  Scenario: input whose lines lack the JSON field says to set json_field
    Given a file "rows.jsonl" with:
      """
      {"body":"request timeout"}
      {"body":"connection reset"}
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["rows.jsonl"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"overview","arguments":{"files":["rows.jsonl"],"json_field":"body"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "true"
    And stdout line 2 has "result.content.0.text" equal to "nothing to search in 'rows.jsonl': no indexable lines; 2 lines have no \"message\" field (set json_field)"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 contains "\"lines\":2,\"types\":2,"

  Scenario: top_k over the cap is an error result, and the cap itself is accepted
    Given a file "app.log" with:
      """
      disk sda is healthy
      kernel panic on dn228
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"top_k":1000}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"top_k":1001}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"x","files":["app.log"],"top_k":1001}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"search","arguments":{"query":"x","index":"corpus.nesso","top_k":1001}}}
      {"jsonrpc":"2.0","id":6,"method":"tools/list"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 contains "\"omitted\":0,\"truncated\":false}"
    And stdout line 3 has "result.isError" equal to "true"
    And stdout line 3 has "result.content.0.text" equal to "top_k must be an integer from 1 to 1000"
    And stdout line 4 has "result.content.0.text" equal to "top_k must be an integer from 1 to 1000"
    And stdout line 5 has "result.content.0.text" equal to "top_k must be an integer from 1 to 1000"
    And stdout line 6 has "result.tools.0.inputSchema.properties.top_k.maximum" equal to "1000"
    And stdout line 6 has "result.tools.1.inputSchema.properties.top_k.maximum" equal to "1000"
    And stdout line 6 has "result.tools.2.inputSchema.properties.top_k.maximum" equal to "1000"

  Scenario: a model that cannot load is a tool error, not a dead server
    Given a directory "empty-models"
    And the environment variable "NESSO_MODEL_DIR" is "empty-models"
    And a file "app.log" with:
      """
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"disk","files":["app.log"]}}}
      {"jsonrpc":"2.0","id":3,"method":"ping"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "true"
    And stdout line 2 content block 1 contains "embedder"
    And stdout line 3 has "result" equal to "{}"

  Scenario: protocol errors are JSON-RPC errors, and the server keeps going
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"tools/list"}
      {"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":3,"method":"resources/list"}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"index","arguments":{}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"arguments":{}}}
      {not json
      [{"jsonrpc":"2.0","id":6,"method":"ping"}]
      {"jsonrpc":"2.0","id":7,"method":"ping"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line count is 8
    And stdout line 1 has "error.code" equal to "-32600"
    And stdout line 1 has "error.message" equal to "server not initialized"
    And stdout line 2 has "result.serverInfo.name" equal to "nesso"
    And stdout line 3 has "error.code" equal to "-32601"
    And stdout line 4 has "error.code" equal to "-32602"
    And stdout line 4 has "error.message" equal to "unknown tool: index"
    And stdout line 5 has "error.code" equal to "-32602"
    And stdout line 6 has "id" equal to "null"
    And stdout line 6 has "error.code" equal to "-32700"
    And stdout line 7 has "error.code" equal to "-32600"
    And stdout line 8 has "result" equal to "{}"
    And stderr is empty

  Scenario: a message with an embedded newline is two parse errors
    Given stdin is:
      """
      {"jsonrpc":"2.0",
      "id":1,"method":"ping"}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line count is 2
    And stdout line 1 has "error.code" equal to "-32700"
    And stdout line 2 has "error.code" equal to "-32700"

  Scenario: a line over the size cap is answered once and skipped
    Given stdin is a line of 9000000 "x"
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line count is 1
    And stdout line 1 has "error.code" equal to "-32600"
    And stdout line 1 has "error.message" equal to "message line is too long"

  Scenario: the same session prints the same bytes, at any thread count
    Given a file "app.log" with:
      """
      disk sda is healthy
      kernel panic on dn228
      payment timeout waiting for the bank
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical"}}}
      {oops
      """
    When I run nesso with arguments mcp --threads 1
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And running nesso again prints the same stdout
    And running nesso with arguments mcp --threads 4 prints the same stdout

  Scenario: tool results hide values by default, and a call can show them
    Given a file "app.log" with:
      """
      login alice@example.org from 10.0.0.7 on dn228
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"by":"new"}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"mode":"lexical","top_k":1}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"by":"new","privacy":false}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"mode":"lexical","top_k":1,"reveal_values":true}}}
      {"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"privacy":false,"reveal_values":true}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 contains "\"text\":\"login <*> from <*> on <*>\"}],\"omitted\":0,"
    And stdout line 2 content block 1 does not contain "\"key\""
    And stdout line 3 content block 1 contains "\"text\":\"login <*> from <*> on <*>\""
    And stdout line 4 has 1 content blocks
    And stdout line 4 content block 1 contains "\"text\":\"login alice@example.org from 10.0.0.7 on dn228\"}],\"omitted\":0,"
    And stdout line 5 content block 1 contains "\"text\":\"login alice@example.org from 10.0.0.7 on dn228\""
    And stdout line 6 has "result.isError" equal to "true"
    And stdout line 6 content block 1 is:
      """
      reveal_values requires privacy
      """
    And stdout line 2 content block 1 does not contain "10.0.0.7"
    And stdout line 2 content block 1 does not contain "alice"
    And stdout line 2 content block 1 does not contain "dn228"
    And stdout line 3 content block 1 does not contain "10.0.0.7"
    And stdout line 3 content block 1 does not contain "alice"
    And stdout line 3 content block 1 does not contain "dn228"
    And stderr is empty

  Scenario: trace rows leave out the trace and span ids unless values are revealed
    Given a file "svc.jsonl" with:
      """
      {"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}}]}]}]}
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["svc.jsonl"],"mode":"lexical","trace":1}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["svc.jsonl"],"mode":"lexical","trace":1,"reveal_values":true}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has 2 content blocks
    And stdout line 2 content block 1 is:
      """
      {"schema_version":2,"record":"trace_line","trace":1,"rank":1,"position":1,"source":"svc.jsonl","kind":"element","line":1,"text":"checkout started"}
      """
    And stdout line 2 content block 2 does not contain "4bf92f3577b34da6a3ce929d0e0e4736"
    And stdout line 3 content block 1 contains "\"trace_id\":\"4bf92f3577b34da6a3ce929d0e0e4736\",\"span_id\":\"00f067aa0ba902b7\""

  Scenario: a server started with --no-privacy shows values unless a call asks for privacy
    Given a file "app.log" with:
      """
      kernel panic on dn228
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"]}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"privacy":true}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"reveal_values":true}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/list"}
      """
    When I run nesso with arguments mcp --no-privacy
    Then the exit code is 0
    And stdout line 2 content block 1 contains "\"text\":\"kernel panic on dn228\""
    And stdout line 3 content block 1 contains "\"text\":\"kernel panic on <*>\""
    And stdout line 4 has "result.isError" equal to "true"
    And stdout line 5 has "result.tools.0.inputSchema.properties.privacy.default" equal to "false"
