# R002 contract prototype — conversation DAG

Synthetic-data reference model for [the R002 contract draft](../../docs/contracts/r002-conversation-dag.md).
C++20, standard library only. No UI, network, provider or ExoUI dependency. Not an integrated component.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Tests (issue #3 acceptance): two independent forks, multi-parent merge retaining sources, cycle and
reference rejection, idempotent retries, stale-head rejection, concurrent append without lost updates
(8 threads × 200 appends), torn terminal write and damaged final frame truncated, interior corruption fails closed without
truncation, deterministic replay, monotonic per-branch revisions without parent mutation,
revert/cherry-pick/archive/restore, and one ID visible in explorer, chat and graph projections.
