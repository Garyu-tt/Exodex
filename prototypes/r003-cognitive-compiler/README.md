# Exodex Cognitive Compiler R003 (experiment)

A provider-independent, std-only Rust prototype of intent compilation: a model or human emits a bounded declarative search specification, the runtime searches a finite grammar, qualifies the first minimum-operation training match against independent holdout cases, and serializes a reusable ability. No generated executable code, shell calls, provider calls or network access.

## Run

From this directory, with Rust stable (edition 2021):

```sh
cargo test --offline
cargo run --offline -- compile examples/log-key.tsv /tmp/exodex-log-key.ability
cargo run --offline -- apply /tmp/exodex-log-key.ability ' ERROR:  Service   Unavailable '
```

Use a new output path each time; compilation refuses to overwrite an existing ability. A model-authored spec consists of tab-separated op, depth, budget, train, and holdout rows. The examples are synthetic, not actual model output. The test asserts a nontrivial search (>100 candidates) and deterministic reuse. No live provider integration or measured monetary savings yet.

## Contract

- Candidate order: increasing operation count, then declared op order. Candidate budget ≤20,000; depth ≤8; input and spec size bounded. Identity is a valid zero-operation program.
- Search uses training examples only; the first training-perfect candidate must pass holdout, otherwise compilation fails closed. No adaptive holdout retries. There is no claim of correctness on all future inputs.
- Serialized abilities are versioned, restricted to the known pure string operations. Reuse does not use the model; qualification depends on the caller supplying meaningful, independent examples. The artifact is not signed or a durable transactional store.
- Output is not overwritten. Crash-safe publication, provenance and automatic ability registry are follow-ups; do not use in production or interpret an arbitrary artifact as independently qualified.
- Provider budget is exactly zero within the executable, so this demonstrates the execution half of intent compilation only. A model call, real task benchmark, and an independent evaluation of generalization are still needed.

## Next gates

1. Add typed task domains and machine-generated specs via authorized provider adapters, count actual provider calls and tokens.
2. Compare against a direct model-only baseline on a fixed unseen corpus, with end-to-end cost and runtime.
3. Add content-addressed registry, provenance, independent validators and atomic publication; integrate with conversation DAG via an agreed contract, not a second journal.
4. Permit sandboxed external evaluators only after separate security and budget design.

This is isolated from R001/R002 and uses no ExoUI or private source.

## R004: persistent transfer between tasks

```sh
cargo run --offline -- learn examples/log-key.tsv /tmp/exodex-registry
# Use the printed ID:
cargo run --offline -- describe /tmp/exodex-registry ID
cargo run --offline -- recall /tmp/exodex-registry ID ' ERROR:  Disk   Full '
```

A new specification first looks for exact qualified records, then tries compatible
existing abilities against its own training examples. The first matching
candidate is checked once on the new holdout; failure stops, not adaptive
selection against holdout. Only if no training match exists does synthesis run.
Reuse and synthesis share the candidate budget. The transfer test uses different
examples and a budget of one: one old ability is inspected, zero new candidates
are synthesized. Records carry their exact original specification, operation
sequence and provenance ID. Stable FNV-1a identifiers are noncryptographic;
files are revalidated and collisions rejected, not treated as signatures.
Publication uses an exclusive temporary file and no-overwrite hard link.
Use a private trusted local directory with synthetic/nonsecret examples only.
Concurrent capacity enforcement, directory fsync, authentic signatures,
encrypted memory, and integration with Noosphere are not implemented.

## R005: compositional synthesis and one-response batches

```sh
cargo run --offline -- batch examples/compose-batch.tsv /tmp/exodex-composition-registry 22
```

The runtime tries compatible learned abilities as macro instructions, composing
two or three in series before falling back to primitive search. It persists
the ordered parent identifiers alongside the flattened validated program.
All macro attempts (including too-long chains) count against the candidate
budget; at most 512 and half of the remaining budget are used for composition.
Only the first training-perfect candidate is checked against holdout.
The batch grammar separates up to 16 complete specifications with a literal
line containing two percent signs. All specs and the aggregate declared budget
are validated before execution. The batch stops on the first failure;
previously accepted tasks remain committed. This is an interface for receiving
one model-produced batch, not an actual provider invocation. The demo is
hand-authored. All operations remain pure string transformations.
