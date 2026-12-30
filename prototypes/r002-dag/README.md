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
(8 threads × 200 appends), one writer per journal across handles and processes, incomplete tail truncated
with preserved evidence, damaged header/length and complete corrupt records failing closed (explicit repair
only), write failure without a partial frame, event-kind domain checked at submit, deterministic replay,
monotonic per-branch revisions without parent mutation,
revert/cherry-pick/archive/restore, and one ID visible in explorer, chat and graph projections.
