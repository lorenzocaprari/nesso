# Export and search recipes

Short recipes that export logs from common stacks and search them with nesso. Each one uses only the flags and input formats in [Usage](usage.md). nesso recognizes OpenTelemetry Collector, Docker `json-file`, journald, and Kubernetes CRI exports from their content, so there is no format flag ([Export formats](usage.md#export-formats)). Fluent Bit, Vector, Loki, and Elasticsearch are included as adapted recipes: write JSON Lines or plain lines, because nesso does not recognize those tools' native output. Replace the example queries and paths with your own.

Matches go to stdout, and skip counts go to stderr. A source read from stdin is printed as `-:`.

## OpenTelemetry Collector file exporter

Write the Collector's `file` exporter with its default JSON format and no compression:

```yaml
exporters:
  file:
    path: /var/log/otel/logs.json
    format: json
```

Leave `compression` unset. The `proto` format is not something nesso reads. Setting `compression: zstd` does not write a standard `.zst` file, and `zstd -dc` cannot read it, unless the Collector's `exporter.file.nativeCompression` gate is on.

Search the file, or the directory that holds it and its rotations:

```bash
nesso grep "payment timeout" /var/log/otel/
nesso index -o otel.nesso /var/log/otel/
nesso search "payment timeout" -i otel.nesso --json
```

Why it works: a top-level `resourceLogs` array is recognized, and the message is each record's `body.stringValue`. A `.json` file with one export record per line is read line by line. Records are numbered `element N`. BM25 also indexes the resource, scope, and log attributes, so `service.name checkout` is a search term. There are no filter flags.

Follow a trace across files, with the number after `=` or a bare `--trace` last ([Follow a trace](usage.md#follow-a-trace)):

```bash
nesso grep "payment timeout" /var/log/otel/ --trace=3
nesso search "payment timeout" -i otel.nesso --trace
```

`--json` match rows add `trace_id` and `span_id` when the record has them. A body that is not a string is skipped.

## journalctl, JSON

```bash
journalctl -u nginx --since today -o json > nginx.jsonl
nesso grep "upstream timed out" nginx.jsonl
```

Or pipe it:

```bash
journalctl -u nginx --since today -o json | nesso grep "upstream timed out" -
```

Why it works: records with `__CURSOR` and `__REALTIME_TIMESTAMP` keys are recognized, and the message is `MESSAGE`. The unit, host, and priority fields are BM25 terms. A `MESSAGE` that journald writes as a byte array is skipped.

## journalctl, export format

```bash
journalctl -b -1 -o export > lastboot.export
nesso index -o boot.nesso lastboot.export
nesso search "out of memory" -i boot.nesso
```

Why it works: a journald export is recognized under any file name, binary fields included. A record is one chunk even when `MESSAGE` spans several lines.

## Docker json-file

Docker's default `json-file` driver writes one JSON object per line, with `log`, `stream`, and `time`. Read the container's log and its rotations (usually as root):

```bash
nesso grep "connection refused" /var/lib/docker/containers/<id>/*-json.log*
```

Why it works: string `log`, `stream`, and `time` keys are recognized in a source read as lines, and the message is `log` without its final newline. `--json-field` does not apply. Name only the log files: the other JSON files in that directory do not hold log records.

## Kubernetes CRI logs on a node

The container runtime writes one file per container under `/var/log/pods`, in the CRI format `2026-01-02T03:04:05.123456789Z stdout F payload`:

```bash
nesso grep "OOMKilled" /var/log/pods/<namespace>_<pod>_<uid>/
```

Why it works: that line shape is recognized and the payload is the message. Lines tagged `P` (partial) are not joined, so each is a record. A gzip-rotated file is inflated and read the same way.

## `kubectl logs` and `docker logs`

These print the container's payload, one line per log line. This is plain text, not CRI and not `json-file`, so nesso reads it as ordinary lines. Pipe it in, or save it:

```bash
kubectl logs deploy/checkout --all-containers --since=1h | nesso grep "payment timeout" -
docker logs web 2>&1 | nesso grep "connection refused" -
kubectl logs deploy/checkout > checkout.log
```

With `--timestamps`, each line starts with a timestamp that nesso cuts before embedding, like any ISO 8601 header.

## Plain files, rotated files, gzip, archives, and stdin

```bash
# Rotations, oldest first. Plain, numbered, and .gz files can be mixed.
nesso grep "disk full" app.log.3.gz app.log.2 app.log.1 app.log

# A directory is read recursively.
nesso grep "auth failure" /var/log/myapp/

# Archives are read in place, with nothing extracted.
nesso grep "disk full" sosreport-host.tar.xz bundle.zip

# Event types that are rare, or new since the older files.
nesso overview app.log.2 app.log.1 app.log --by new

# stdin is read as lines and is not decompressed.
zstd -dc journal.log.zst | nesso grep "disk full" -
```

Why it works: `.gz` selects its format by the name under it, `.tar`, `.tgz`, `.tar.gz`, `.tar.xz`, and `.zip` are read member by member, and `-` is stdin ([Files](usage.md#files)). `.zst` is not decompressed by nesso, so pipe it in as above.

## Fluent Bit (adapted)

nesso does not recognize Fluent Bit's default file output (`tag: [timestamp, {record}]`). Configure the `file` output to write one JSON object per line, and give the file a `.jsonl` name so nesso reads it as JSON:

```
[OUTPUT]
    Name   file
    Match  *
    Format plain
    Path   /var/log/fluent-bit
    File   app.jsonl
```

```bash
nesso grep "connection refused" /var/log/fluent-bit/app.jsonl --json-field log
```

Why it works: `Format plain` writes the record as JSON, without the tag and timestamp. The tail input stores the line in a top-level `log` string, so `--json-field log` keeps it. If you parse or rename fields, pass the key that holds the message. A `.log` name is read as lines, and `--json-field` does not apply.

## Vector (adapted)

nesso does not recognize Vector's other encodings. A `file` sink with `encoding.codec: json` writes one JSON object per line. Give the path a `.jsonl` name:

```yaml
sinks:
  file:
    type: file
    inputs: [parse]
    path: /var/log/vector/app.jsonl
    encoding:
      codec: json
```

```bash
nesso grep "connection refused" /var/log/vector/app.jsonl
```

Why it works: with Vector's default schema, the log line is a top-level `message` string, which is nesso's default `--json-field`. If you set `schema.log_namespace: true`, that shape changes; use `encoding.codec: text` instead, which writes the `message` field as plain lines. For `compression: gzip`, name the file `app.jsonl.gz`.

## Loki (adapted)

nesso does not read Loki's store. Export with `logcli`, then search the file:

```bash
logcli query '{app="checkout"}' --since=1h --limit=5000 --output=raw > checkout.log
nesso grep "payment timeout" checkout.log
```

`--output=raw` prints only the log line. `--output=jsonl` writes one object per line with `timestamp`, `labels`, and `line`; use that with `--json-field line` and a `.jsonl` name.

## Elasticsearch (adapted)

nesso does not read Elasticsearch's `_search` response. Flatten each hit's `_source` to JSON Lines, then search:

```bash
curl -sS -H 'Content-Type: application/json' \
  "$ELASTICSEARCH_URL/logs-*/_search?size=1000" \
  -d '{"query":{"query_string":{"query":"timeout"}}}' \
  | jq -c '.hits.hits[]._source' > es.jsonl
nesso grep "timeout" es.jsonl
```

Why it works: `--json-field` only sees top-level keys, so the `jq` step is required. The default field is `message`, which matches ECS. If your documents use another top-level string, pass `--json-field` with that key. `size=1000` is one page of hits; page or use `search_after` if you need more. A Kibana CSV export is not a format nesso reads.

## Next

[Usage](usage.md) has the full input contract, and the [quick start](quick-start.md) covers sosreports and shell output.
