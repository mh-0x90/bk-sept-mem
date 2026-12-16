# Meridian

Meridian is an embedded C++17 binary telemetry broker and in-memory key-value engine designed for low-latency sensor fanout, metric aggregation, and structured state snapshots.

## Subsystems

- **Memory Management (`arena`, `slab_cache`, `ring_buffer`, `common`)** — Bump-pointer arena pools, power-of-two LRU slab caching, circular session I/O rings, and copy-on-write reference-counted buffers.
- **Wire Protocol & Codecs (`wire_format`, `varint`, `codec`)** — CRC-verified binary framing (`MRDN`), frame header attributes, zigzag varints, run-length escape compression, and delta-encoded integer blocks.
- **Routing & Filtering (`radix_router`, `query_filter`, `config`)** — Hierarchical topic routing with single-level (`*`) and multi-level (`**`) wildcards alongside tagged-value attribute predicates.
- **Storage, Durability & Snapshots (`hash_index`, `storage_engine`, `wal_journal`, `timeseries`, `multipart`, `snapshot`)** — Chained FNV-1a indexing, typed record payloads (blobs, metrics, streams), write-ahead log replay, chunked time-series windows, multipart object assembly, and binary state snapshots.
- **Session & Broker Runtime (`session`, `broker`, `tools/meridian_cli.cpp`)** — Stateful client frame pipelines, fanout quota tracking, batch execution, and a local CLI probe tool.

## Building & Testing
 
Using GNU Make:

```sh
make -j4
make test
./bin/meridian-cli probe 2000
```

With sanitizers enabled:

```sh
make clean
make SANITIZE=address,undefined test
```

Using CMake (when available):

```sh
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
ctest --test-dir build --output-on-failure
```
