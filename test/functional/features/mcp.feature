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
    And stdout contains "--session-memory"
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
    And stdout line 1 has "result.instructions" equal to "Use grep first when looking for log lines by meaning, an error description, or an id across large logs; it ranks lines and returns few bytes. Use search to repeat questions on the same files. Use overview to see what kinds of lines a log holds. Built-in tools are better for an exact count, a regular expression, or reading lines around a known line number."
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
    And stdout line 2 has "result.tools.0.inputSchema.properties.privacy.default" equal to "true"
    And stdout line 2 has "result.tools.1.inputSchema.properties.privacy.default" equal to "true"
    And stdout line 2 has "result.tools.0.inputSchema.properties.top_k.default" equal to "10"
    And stdout line 2 has "result.tools.0.inputSchema.properties.max_bytes.default" equal to "8192"
    And stdout line 2 has "result.tools.1.inputSchema.properties.top_k.default" equal to "5"
    And stdout line 2 has "result.tools.1.inputSchema.properties.format.enum" equal to "[\"text\",\"json\"]"
    And stdout line 2 has "result.tools.2.inputSchema.properties.format.enum" equal to "[\"text\",\"json\"]"
    And stdout does not contain "\"title\""
    And stdout does not contain "\"additionalProperties\""
    And stdout does not contain "\"minimum\""
    And stdout does not contain "\"maximum\""
    And stdout does not contain "\"reveal_values\""
    And stdout does not contain "\"host\""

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
      {"schema_version":2,"record":"overview","by":"rare","lines":3,"types":2,"source":"app.log","rows":[{"rank":1,"count":1,"first_seen":2,"last_seen":2,"line":2,"text":"kernel panic on <*>"},{"rank":2,"count":2,"first_seen":1,"last_seen":3,"line":1,"text":"disk sda is healthy"}],"omitted":0,"truncated":false}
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
      {"schema_version":2,"record":"overview","by":"new","lines":3,"types":2,"source":"app.log","rows":[{"rank":1,"count":1,"first_seen":2,"last_seen":2,"line":2,"text":"kernel panic on <*>"}],"omitted":1,"truncated":false}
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
    And stdout line 2 content block 1 contains "\"types\":12,\"source\":\"app.log\",\"rows\":[{\"rank\":1,\"count\":1,\"first_seen\":12,\"last_seen\":12,\"line\":12,\"text\":\"mu event\"}"
    And stdout line 2 content block 1 contains "{\"rank\":10,"
    And stdout line 2 content block 1 does not contain "{\"rank\":11,"
    And stdout line 2 content block 1 contains "\"omitted\":2,\"truncated\":false}"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 contains "\"source\":\"wide.log\",\"rows\":[{\"rank\":1,\"count\":1,\"first_seen\":2,\"last_seen\":2,\"line\":2,\"text\":\"second wide line yyy"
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
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"top_k":2,"mode":"lexical","format":"json"}}}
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
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"search","arguments":{"query":"payment timeout","index":"corpus.nesso","top_k":1,"mode":"lexical","format":"json"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 is a schema_version 2 match of rank 1
    And stdout line 2 content block 1 contains "\"text\":\"payment timeout waiting for the bank\""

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
    And stdout line 2 has "result.content.0.text" equal to "nothing to search in 'rows.jsonl': no indexable lines; 2 lines have no \"message\" field (set json_field); top-level string fields: body"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 contains "\"lines\":2,\"types\":2,"

  Scenario: a wrong json_field lists the string fields and identical lines collapse
    Given a file "rows.jsonl" with:
      """
      {"body":"event 4bf92f3577b34da6a3ce929d0e0e4736","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","severity":"ERROR","service":"checkout"}
      {"body":"event 4bf92f3577b34da6a3ce929d0e0e4736","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","severity":"ERROR","service":"checkout"}
      {"body":"inventory 4bf92f3577b34da6a3ce929d0e0e4736","trace_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","severity":"INFO","service":"inventory"}
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["rows.jsonl"],"json_field":"traceId"}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"4bf92f3577b34da6a3ce929d0e0e4736","files":["rows.jsonl"],"json_field":"body","privacy":false,"top_k":5,"trace":"4bf92f3577b34da6a3ce929d0e0e4736"}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"4bf92f3577b34da6a3ce929d0e0e4736","files":["rows.jsonl"],"json_field":"body","privacy":false,"service":"inventory","level":"info"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "true"
    And stdout line 2 has "result.content.0.text" equal to "nothing to search in 'rows.jsonl': no indexable lines; 3 lines have no \"traceId\" field; top-level string fields: body, service, severity, trace_id"
    And stdout line 2 content block 1 does not contain "set json_field"
    And stdout line 3 has "result.isError" equal to "false"
    And stdout line 3 content block 1 contains "event 4bf92f3577b34da6a3ce929d0e0e4736 x2 also 2"
    And stdout line 3 content block 1 does not contain "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
    And stdout line 4 has "result.isError" equal to "false"
    And stdout line 4 content block 1 contains "inventory 4bf92f3577b34da6a3ce929d0e0e4736"
    And stdout line 4 content block 1 does not contain "x2"

  Scenario: top_k over the cap is an error result that names the range, and the cap itself is accepted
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
    And stdout line 6 has "result.tools.0.inputSchema.properties.top_k.default" equal to "10"
    And stdout line 6 has "result.tools.1.inputSchema.properties.top_k.default" equal to "5"
    And stdout does not contain "\"maximum\""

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

  Scenario: a repeated grep in one session returns the same result, with or without kept state
    Given a file "app.log" with:
      """
      disk sda is healthy
      kernel panic on dn228
      payment timeout waiting for the bank
      payment timeout waiting for the bank
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical"}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical"}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical"}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical","format":"json"}}}
      {"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"mode":"lexical","format":"json"}}}
      """
    When I run nesso with arguments mcp --threads 1
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 content block 1 contains "payment timeout waiting for the bank"
    And stdout lines 2 and 3 have the same "result"
    And stdout lines 2 and 4 have the same "result"
    And stdout lines 5 and 6 have the same "result"
    And running nesso with arguments mcp --threads 1 --session-memory 0 prints the same stdout
    And running nesso with arguments mcp --threads 4 prints the same stdout
    And running nesso with arguments mcp --threads 4 --session-memory 0 prints the same stdout

  Scenario Outline: --session-memory takes a whole number of bytes, on mcp only
    Given a file "app.log" with:
      """
      disk sda is healthy
      """
    When I run nesso with arguments <arguments>
    Then the exit code is 2
    And stdout is empty
    And stderr contains "--session-memory"

    Examples:
      | arguments                                   |
      | mcp --session-memory -1                     |
      | mcp --session-memory 1.5                    |
      | mcp --session-memory 512MB                  |
      | grep query {dir}/app.log --session-memory=0 |
      | overview {dir}/app.log --session-memory=0 |

  Scenario: tool results hide values by default, and privacy false shows them
    Given a file "app.log" with:
      """
      login alice@example.org from 10.0.0.7 on dn228
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"by":"new"}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"mode":"lexical","top_k":1,"format":"json"}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"by":"new","privacy":false}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"mode":"lexical","top_k":1,"reveal_values":true}}}
      {"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"privacy":false,"reveal_values":true}}}
      {"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"grep","arguments":{"query":"login","files":["app.log"],"mode":"lexical","top_k":1,"privacy":false}}}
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
    And stdout line 5 has "result.isError" equal to "true"
    And stdout line 5 content block 1 is:
      """
      unknown argument: reveal_values
      """
    And stdout line 6 has "result.isError" equal to "true"
    And stdout line 6 content block 1 is:
      """
      unknown argument: reveal_values
      """
    And stdout line 7 has "result.isError" equal to "false"
    And stdout line 7 content block 1 contains "login alice@example.org from 10.0.0.7 on dn228"
    And stdout line 2 content block 1 does not contain "10.0.0.7"
    And stdout line 2 content block 1 does not contain "alice"
    And stdout line 2 content block 1 does not contain "dn228"
    And stdout line 3 content block 1 does not contain "10.0.0.7"
    And stdout line 3 content block 1 does not contain "alice"
    And stdout line 3 content block 1 does not contain "dn228"
    And stderr is empty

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
    And stdout line 4 content block 1 is:
      """
      unknown argument: reveal_values
      """
    And stdout line 5 has "result.tools.0.inputSchema.properties.privacy.default" equal to "false"

  Scenario: grep returns one text block with a source header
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
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"top_k":2,"mode":"lexical","format":"text"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 has "result.isError" equal to "false"
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 is:
      """
      == app.log
      2:0.91:payment timeout on node <*>
      3:0.91:payment timeout on node <*>
      """
    And stdout line 2 content block 1 has 3 lines
    And stdout line 2 content block 1 does not contain "\"score\""
    And stdout line 3 content block 1 is:
      """
      == app.log
      2:0.91:payment timeout on node <*>
      3:0.91:payment timeout on node <*>
      """

  Scenario: two files repeat the header when the source changes
    Given a file "a.log" with:
      """
      payment timeout
      disk sda is healthy
      payment timeout on the primary node of the cluster today
      """
    And a file "b.log" with:
      """
      payment timeout on node 1
      disk sda is healthy
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["a.log","b.log"],"top_k":3,"mode":"lexical"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 has 1 content blocks
    And stdout line 2 content block 1 is:
      """
      == a.log
      1:1.48:payment timeout
      == b.log
      1:1.08:payment timeout on node <*>
      == a.log
      3:0.74:payment timeout on the primary node of the cluster today
      """

  Scenario: group appends xN to a group of more than one line
    Given a file "app.log" with:
      """
      payment timeout on node 1
      payment timeout on node 2
      payment timeout on node 3
      disk sda is healthy
      payment retry scheduled
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"top_k":2,"mode":"lexical","group":true}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["app.log"],"top_k":1,"mode":"lexical","group":true,"format":"json"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 content block 1 has 3 lines
    And stdout line 2 content block 1 line 1 is "== app.log"
    And stdout line 2 content block 1 line 2 is "1:0.78:payment timeout on node <*> x3"
    And stdout line 2 content block 1 line 3 is "5:0.34:payment retry scheduled"
    And stdout line 3 content block 1 is a schema_version 2 match of rank 1
    And stdout line 3 content block 1 contains "\"occurrences\":3"

  Scenario: a line with a tab and an escape prints as one row, and invalid UTF-8 prints U+FFFD
    Given a file "odd.log" with hex:
      """
      70 61 79 6d 65 6e 74 09 74 69 6d 65 6f 75 74 1b 5b 32 4a 20 6e 6f 77 0a
      62 61 64 20 ff 20 70 61 79 6d 65 6e 74 20 74 69 6d 65 6f 75 74 0a
      64 69 73 6b 20 73 64 61 20 69 73 20 68 65 61 6c 74 68 79 0a
      """
    And stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"payment timeout","files":["odd.log"],"top_k":2,"mode":"lexical"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And every stdout line is a JSON-RPC message
    And stdout line 2 content block 1 has 3 lines
    And stdout line 2 content block 1 line 1 is "== odd.log"
    And stdout line 2 content block 1 line 2 is "2:0.94:bad � payment timeout"
    And stdout line 2 content block 1 line 3 is "1:0.94:payment timeout [2J now"

  Scenario: text rows hide values by default, and privacy false shows them
    Given a file "app.log" with:
      """
      2026-12-02T10:00:00Z dn228 sshd[4242]: accepted login for alice@example.org from 10.0.0.7 session 123e4567-e89b-12d3-a456-426614174000
      2026-12-02T10:00:05Z dn229 sshd[4243]: accepted login for bob@example.org from 10.0.0.8 session 223e4567-e89b-12d3-a456-426614174001
      disk sda is healthy
      """
    When I run nesso with arguments index -o corpus.nesso app.log
    Then the exit code is 0
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"grep","arguments":{"query":"accepted login","files":["app.log"],"top_k":2,"mode":"lexical"}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"search","arguments":{"query":"accepted login","index":"corpus.nesso","top_k":2,"mode":"lexical"}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"grep","arguments":{"query":"accepted login","files":["app.log"],"top_k":2,"mode":"lexical","privacy":false}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 content block 1 is:
      """
      == app.log
      1:0.80:<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
      2:0.80:<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
      """
    And stdout line 3 content block 1 is:
      """
      == app.log
      1:0.80:<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
      2:0.80:<*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
      """
    And stdout line 2 content block 1 does not contain "dn228"
    And stdout line 2 content block 1 does not contain "10.0.0.7"
    And stdout line 2 content block 1 does not contain "123e4567"
    And stdout line 2 content block 1 does not contain "alice"
    And stdout line 2 content block 1 does not contain "example.org"
    And stdout line 2 content block 1 does not contain "bob"
    And stdout line 2 content block 1 does not contain "10.0.0.8"
    And stdout line 2 content block 1 does not contain "dn229"
    And stdout line 4 content block 1 contains "alice@example.org from 10.0.0.7 session 123e4567"
    And stdout line 4 content block 1 contains "dn229 sshd[4243]: accepted login for bob@example.org from 10.0.0.8"

  Scenario: format json on search returns the schema_version 2 rows
    Given a file "app.log" with:
      """
      disk sda is healthy
      payment timeout waiting for the bank
      """
    When I run nesso with arguments index -o corpus.nesso app.log
    Then the exit code is 0
    Given stdin is:
      """
      {"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
      {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"search","arguments":{"query":"payment timeout","index":"corpus.nesso","top_k":1,"mode":"lexical"}}}
      {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"search","arguments":{"query":"payment timeout","index":"corpus.nesso","top_k":1,"mode":"lexical","format":"json"}}}
      {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"search","arguments":{"query":"payment timeout","index":"corpus.nesso","format":"xml"}}}
      {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"],"format":"json"}}}
      """
    When I run nesso with arguments mcp
    Then the exit code is 0
    And stdout line 2 content block 1 is:
      """
      == app.log
      2:1.27:payment timeout waiting for the bank
      """
    And stdout line 3 has 1 content blocks
    And stdout line 3 content block 1 is a schema_version 2 match of rank 1
    And stdout line 3 content block 1 contains "\"text\":\"payment timeout waiting for the bank\""
    And stdout line 4 has "result.isError" equal to "true"
    And stdout line 4 has "result.content.0.text" equal to "format must be one of: text, json"
    And stdout line 5 has "result.isError" equal to "true"
    And stdout line 5 has "result.content.0.text" equal to "unknown argument: format"
