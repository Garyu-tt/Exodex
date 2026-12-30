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

## R006: one-response provider boundary and real engineering benchmark

```sh
cargo run --offline -- request examples/log-key.tsv > /tmp/exodex-request.txt
# Pass this request to one explicitly authorized model using its official interface.
# Supply the model response as proposal.tsv; never send holdout data to the model.
# Manual fixture for offline testing:
cargo run --offline -- accept examples/log-key.tsv examples/manual-proposal.tsv /tmp/exodex-provider-registry
cargo run --offline -- benchmark /tmp/exodex-benchmark-new
```

The provider-neutral request/accept interface deliberately does not launch an
arbitrary command or reach a network. The operator supplies the one authorized
response, containing only an ordered subset of known operations and optional
depth. It cannot replace tests, increase budget/depth, execute commands, or add
operations outside the task allowlist. The host retains the independent holdout.
Only nonsecret data should be given to the provider. The runtime records zero
provider calls because it makes none itself; the external provider's requests,
tokens and cost are not measured. The checked in response is hand-authored.

The benchmark uses exact public step labels from GitHub Actions run
[Exodex 52619207847](https://github.com/Garyu-tt/Exodex/actions/runs/52619207847)
and [ExoUI 50401369004](https://github.com/Garyu-tt/ExoUI/actions/runs/50401369004),
deduplicated globally. It constructs canonical diagnostic grouping keys
(ascii lowercase + whitespace collapsed to a separator; not filenames or
unique IDs). 19 real labels: four training and 15 held-out, plus one synthetic
training guard for extra whitespace. Cold uses a separate empty registry per
cohort, warm uses a shared registry. A direct Rust oracle provides the expected
keys and an ordinary algorithm baseline. The benchmark checks every result
against that oracle, then reports candidate counts and wall-clock timings
(including registry operations on cold/warm paths). Small fixture timings are
informational; counts measure candidate evaluation, not saved LLM calls.
The fixture is public and contains step labels, not private log contents.
No production integration, direct LLM baseline, or token/cost claim yet.

## R007: virtual context and exact on-demand paging

```sh
cargo run --offline -- context src/registry.rs 2048 'budget inspected' -
# Mandatory source line ranges, if known, use e.g. 1-3,9 instead of -.
# Obtain the snapshot ID from the header of the packed result.
cargo run --offline -- page src/registry.rs SNAPSHOT_ID 1 10 2048
cargo run --release --offline -- context-bench
```

The packer ranks exact lexical matches and preserves mandatory lines first.
Every result is labelled with its original line number and a source fingerprint.
Paging rejects stale source fingerprints; mandatory ranges and explicit pages
fail if the complete records exceed budget. Budgets count actual UTF-8 output
bytes, including addresses/header, not estimated provider tokens. Source data
stays outside the model until selected. No LLM calls. FNV-1a is an accidental
change detector, not a cryptographic authenticity guarantee; use an authorized,
trusted local workspace with nonsecret inputs. Lines are logical UTF-8 lines
(CRLF normalized by Rust lines); this is not general lossless whole-file compression.
Selection is lexical, not semantic; optional relevant lines may be omitted
when budget is insufficient. No automatic prompt-cache or model-window control.
The benchmark uses the real registry source and three declared budget-control
anchors, plus exact page recovery, and measures byte reduction/anchor recall,
not LLM task success.

## R008: global multi-source context

```sh
cargo run --offline -- bundle examples/context-manifest.tsv 4096 'budget inspected proposal authorized depth scope batch'
# Recover a source line using its alias and the exact fingerprint from the result:
cargo run --offline -- bundle-page examples/context-manifest.tsv registry SNAPSHOT_ID 126 126 1024
cargo run --release --offline -- bundle-bench
```

The explicit manifest contains alias, local path (relative to working directory),
and mandatory line ranges, separated by tabs. Only operator-selected, trusted
local files are read. At most 16 sources, 8 MiB and 200,000 logical lines per
corpus; output bytes including metadata and addresses are globally bounded.
Required lines precede optional lexical matches; ranking is global with
deterministic file interleaving on ties. A page reopens only the named manifest
entry and rejects stale fingerprints. This is context retrieval, not semantic
compression or model KV-cache manipulation. No automatic model call.
The three-file real-code benchmark compares five predetermined source anchors
with a naive prefix baseline under the same 4096-byte budget and separately
checks address recovery. The result is lexical anchor recall, not an LLM score.


## R009: bounded context sessions

```sh
# Type requests on stdin, using literal tab separators; EOF closes the session.
cargo run --offline -- session examples/context-manifest.tsv 8192
# Or reproducible searches in a single session:
printf 'find\t2048\tbudget inspected\nfind\t2048\tbudget inspected\n' |
  cargo run --offline --quiet -- session examples/context-manifest.tsv 8192
cargo run --release --offline -- session-bench
```

The opening frame gives source aliases, snapshot IDs, source sizes and mandatory
pins. Requests are TSV: `find<TAB>BYTES<TAB>QUERY` for ranked unseen lexical
matches, or `page<TAB>ALIAS<TAB>ID<TAB>START<TAB>END` for an inclusive
address range (max 256 logical lines). All frames end with an exact END line.
A repeated page or search may emit an empty delta frame. The session never
re-emits an alias/line location, even across pins, searches and overlapping
pages; distinct addresses with identical text are not conflated. A requester
must retain earlier frames to reconstruct all retrieved context. Search is
best effort and can omit lines that do not fit; pages and opening pins are
all-or-nothing. An invalid request terminates the CLI with nonzero status;
a smaller page can be chosen before sending it. The in-memory state is
not durable across process restarts.

The shared budget counts **all stdout UTF-8 bytes** including the opening
directory, pins, addresses and empty-response framing. Up to 64 requests,
each at most 1024 input bytes including its newline, and the R008 corpus
limits apply. Every request reopens the operator-selected manifest files
and compares their exact bytes against its original bounded snapshots before
returning any delta, including replays. Change detection is at read time,
not an atomic filesystem snapshot or authentication boundary; only trusted,
authorized, nonsecret local files are supported. No further paths can be
selected through stdin. This deliberately trades bounded local I/O and memory
for a small, reproducible output stream.

The benchmark reads actual registry, protocol and runtime source windows around
three declared budget/authorization anchors. It runs the same nine overlapping
page requests with and without re-emitting earlier addresses, verifies exact
union coverage, checks cumulative byte accounting, and reports the measured
bytes for identical addressed records and framing. This is not a measurement
of LLM input tokens, provider billing, context-window space or prompt-cache
reuse. There is no provider call or automatic model integration.


## R010: runnable instance and bounded self-improvement

Build once using Rust stable:

```sh
cargo build --release --offline
target/release/exodex-cognitive-compiler autotrain-demo ./local-registry
target/release/exodex-cognitive-compiler autotrain-demo ./local-registry
target/release/exodex-cognitive-compiler status ./local-registry
# Learn from your own authorized batch of complete task specifications:
target/release/exodex-cognitive-compiler autotrain examples/compose-batch.tsv ./other-registry 22
target/release/exodex-cognitive-compiler autotrain-bench ./new-benchmark-dir
```

On Windows use `target\release\exodex-cognitive-compiler.exe` (or the executable
from the Windows CI artifact). Linux and Windows CI build and run the standalone
binary before publishing the corresponding artifacts. No cargo, model, or
network connection is required by the built binary.

The autonomous cycle preflights every spec and a common candidate budget,
qualifies tasks in order, persists validated programs, and uses them as its
next task's policy and compositional knowledge. In addition to R004/R005
reuse, the adaptive runner orders the allowed primitive instructions by
support across distinct already-qualified programs; stable ties preserve
the operator's original ordering. It never extends the allowlist or increases
the supplied depth or budget. Exact task replay uses the same persistent
record. A holdout rejection stops the cycle; it is never a retry/search
oracle. New tasks must carry operator-authorized independent examples.
This is local skill/policy improvement, not model-weight training,
source-code self-modification or unrestricted autonomous research.

The two-arm demo benchmark uses the same two cohorts of real public CI labels
and synthetic guards with identical budgets and seed task. Both arms can transfer
and compose existing abilities; the second task needs a previously unused
underscore primitive and is synthesized in both arms. Only the adaptive arm
learns primitive ordering from the first accepted program. Both are checked
against direct string-normalization oracles; the adaptive arm is rerun with
the persistent registry and must use zero new candidate evaluations. Counters
measure attempted programs, not time, prior-record revalidation, policy ranking,
disk I/O, provider calls saved, or monetary cost. No general performance claim.

### Existing Frontear neural interface

The operator's existing [Frontear](https://github.com/Garyu-tt/Frontear) is the
neural presentation engine, not a new renderer or an LLM provider. CI verifies
against its exact upstream revision [7c81719a](https://github.com/Garyu-tt/Frontear/commit/7c81719a023a091aa9fe73d9a84a7896ae2d220a).
Its source is not copied into this project. A separate trusted checkout is used:

```sh
target/release/exodex-cognitive-compiler status ./local-registry > status.json
node scripts/frontear-bridge.mjs /path/to/Frontear status.json
```

The status command emits typed, read-only ability objects without raw examples.
The bridge calls Frontear's actual `createFrontier().layout()` and independent
`verifyLayout()` and rejects any repaired, missing, duplicate or invalid item.
It returns the verified presentation plan as JSON; GUI mounting, live
provider binding, and durable Frontear neural weights are not implemented.
The bridge requires a trusted local Frontear checkout and Node 20+.
No new ExoUI shell or provider is introduced. R001/R002 remain untouched.


## R011: local ExoDisk and agent mailbox

Historical R011 behavior (superseded by R014): the release binary could be double-clicked. It used
`%USERPROFILE%\Exodex\Exodex.exodisk` on Windows or
`$HOME/Exodex/Exodex.exodisk` on other systems and opened a browser dashboard
on a randomly allocated **loopback-only** port. ExoDisk is a directory-backed
logical file system, not a kernel filesystem or mounted virtual block device.
Back it up with the application stopped. No administrator rights, autostart
service, firewall change, raw drive access, or new renderer is required.
On packaged CI builds the pinned public Frontear ranking and verification
modules are embedded from the separate checkout; a source-only build without
EXODEX_FRONTEAR_DIR shows an explicitly labelled deterministic list instead.

The disk has FORMAT, registry, inbox, outbox, commands, claims, receipts and
scratch directories. Immutable records are published with exclusive temporary
files and no-overwrite hard links. Up to 128 messages and commands, 4096 bytes
per message, 16384 per reply, and 65536 per command. The trusted local disk
is not an encryption or adversarial filesystem boundary. No garbage collection
or crash-durability guarantee beyond the publication protocol. The worker
claims each command before execution and never automatically retries a claim;
a stale worker.lock requires operator inspection before recovery. Close the
legacy diagnostic viewer to stop its worker. No background service is installed.

```
Exodex.exe disk-init ROOT
Exodex.exe disk-serve ROOT
Exodex.exe disk-status ROOT
Exodex.exe disk-message ROOT MESSAGE_FILE
Exodex.exe disk-command ROOT COMMAND_FILE
Exodex.exe disk-pump ROOT
```

The viewer sends messages into inbox and displays outbox, validated registry
objects and command receipts. The assistant can read status and enqueue
commands using the same CLI on an authorized connected computer. A command
file starts with EXODEX-COMMAND-1, a verb line, a blank line and optional
payload. The exact allowed verb lines are:

- `ping` (empty payload)
- `demo` (empty payload; bounded built-in training)
- `learn<TAB>BUDGET` (complete qualified batch plan as payload)
- `reply<TAB>MESSAGE_ID` (reply text as payload)
- `codex<TAB>MESSAGE_ID` (empty payload; one explicit CLI invocation)

The Codex command uses the installed official CLI and its existing account,
read-only sandbox, explicit working directory, and ephemeral session. It
passes only the message and typed registry status in the prompt, requests a
text reply and does not execute model-proposed commands. It may consume the
account allowance; only explicitly queued requests invoke it. This is a
separate agent invocation, not automatic delivery into an existing ChatGPT
conversation. A non-success, timeout or already claimed command is not retried.
The standard runtime makes zero provider calls unless a codex command is
explicitly executed. No credential extraction or account-limit bypass.
The dashboard's write endpoints require loopback Host, same Origin and
a custom header; no public network listener or CORS. Local trusted processes
can still access the disk. No arbitrary shell/runtime commands are accepted.

CI checks the actual release binary's loopback dashboard, embedded Frontear
assets, cross-origin rejection, message reply, queued training, and restart
readback on Linux and Windows. CI uses a manual reply, not a live LLM.


## R012: explicitly selected provider and proposal qualification

Select a model actually listed for your authorized Codex account, e.g. inspect
`codex debug models` using your installed CLI, then:

```
Exodex.exe disk-provider ROOT MODEL
```

No global Codex settings are edited. No fallback, hidden models or account-limit
workaround is attempted. The selected model is stored in append-only ExoDisk
provider history and applies at execution time. Existing R011 disks are
extended with providers and specs directories without replacing knowledge.

- `prepare` + blank line + a full existing R003 task specification: creates
  its prepared mailbox request, with original holdout excluded from prompt.
- `codex<TAB>MESSAGE_ID`: explicitly invoke the configured official CLI in
  read-only mode, in a new empty working directory; save the response.
- `qualify<TAB>MESSAGE_ID`: separately authorize qualification of a prepared
  message's proposal, whether supplied by Codex or a manually authorized reply.
  Reconstruct the original specification with only the authorized operation
  subset and depth; the task budget and independent holdout stay unchanged.
  A successful result is persisted through the existing registry revalidation.
  No provider is invoked during qualification. Rejected proposals cannot publish.

The viewer offers an explicit qualification button on prepared replies. Local
command data is not a security boundary: CLI sandbox read-only is not a
guarantee that all other filesystem reads are impossible. The adapter supplies
only the training prompt, isolates its working directory, requests no tools,
and rejects any reported tool/unknown event before accepting output. It
audits the CLI's actual JSONL event types and one completed turn, including
the reported input, cached input and output token counters. This does not
establish a bound on internal provider retries, money, or billing savings.
No automatic retries, no automatic model-generated shell action, and no raw
provider stderr published; categorized errors are shown in the receipt.
Tests use synthetic event streams, not a live model.


## R013: restricted provider preflight

Before a model turn the adapter makes bounded local CLI metadata calls:
`codex mcp list --json` with invocation-scoped restrictions. It disables
the installed CLI's shell and multi-agent features, requests disabled web
search, overrides enabled MCP servers with explicitly disabled inert
transports, and verifies the returned server catalog is disabled. This
does not change global config or authenticate a new account. If preflight
cannot verify the catalog, no provider turn is launched. Catalog metadata
may contain configuration values and is never persisted, printed or sent
in the prompt; only names and enabled states are used.

The JSONL audit follows the item protocol of
[Codex CLI 0.144.4](https://github.com/openai/codex/blob/rust-v0.144.4/codex-rs/exec/src/exec_events.rs).
The documented local todo-list event is allowed (it is a plan, not external
execution). Command, file-change, MCP, web, collaboration, error and unknown
items remain disallowed. Rejections report exact safe event type names and,
when a completed turn reports usage, its token counters. They do not
publish a reply or skill. This is a fail-closed application acceptance gate,
not an OS sandbox or proof that a provider's internals have no other tools.
No failed command is retried automatically.

## R014: native ExoUI consumer

`native/` is a C++20 Windows application consuming the separately authorized
ExoUI 0.2 Widgets and Win32 installed package (integration candidate
`09c3abd4ce470fc8b1204d856c7a49240a53d714`). No private framework sources,
headers, built framework or linked GUI artifacts belong in the public repository
or its public artifacts. No webview, HTML renderer or listening socket is used
by this host. The earlier browser viewer remains accessible **only** via the
explicit legacy diagnostic command `disk-serve ROOT`.

Build in an authorized Windows environment with the installed ExoUI package:
```powershell
cargo build --release --offline
cmake -S native -B native-build -DCMAKE_PREFIX_PATH=C:/path/to/installed/ExoUI
cmake --build native-build --config Release
Copy-Item target/release/exodex-cognitive-compiler.exe native-build/Release/Exodex-core.exe
ctest --test-dir native-build -C Release --output-on-failure
Start-Process -Wait -PassThru native-build/Release/Exodex.exe -ArgumentList @('--smoke', "$env:TEMP\Exodex-native-fresh")
```

Launch `Exodex.exe` beside `Exodex-core.exe`. The default disk stays at
`%USERPROFILE%\Exodex\Exodex.exodisk`; `--disk DIRECTORY` explicitly selects
another disk. The standalone Rust core is still std-only and does not open a
browser on an empty argument list. No existing disk migration is required.
Close the native window to stop polling and dispatch of new work; an already
claimed command may finish in its child process. A stale claim is not retried.
Do not run the legacy viewer and native UI concurrently during a release switch.

Five roots: Home (mailbox, explicit Codex reply and qualify); Agents (provider
status); Projects (qualified ability registry); Automations (bounded demo,
specification preparation, command receipts); Settings (disk and model ID).
The native UI queries `disk-native-state ROOT`, with a versioned wire format
and hex UTF-8 fields. Writes use `disk-native-message ROOT`,
`disk-native-command ROOT`, and `disk-native-provider ROOT` with bounded
UTF-8 stdin. The Rust implementation validates every command at its existing
execution boundary. A separately scheduled `disk-pump ROOT` consumes only
already-queued commands with the same no-replay rule. UI polling does not
automatically invoke a provider. The existing assistant/agent command
interface continues to operate against the same directory and disk format.

The headless native smoke exercises the real core process, persists a message
and qualified abilities, and composes all five actual ExoUI surfaces; it is
not a physical GPU screenshot or live model integration test.


## R015 — shared native shell and independently updatable modules

The host now consumes ExoUI's existing `computeShellLayout`, client chrome,
navigation, inputs, theme and controls, following the EmergMesh Companion
0.5.0 reference. It uses the canonical five-root layout, section context pane,
workspace and status bar. Navigation hit geometry and actual text scene
bounds are tested at two DIP dimensions. The previous 40-DIP nav rows were
incorrect for the tall navigation widget.

### Workspace map

| Root | Available views in this prototype | Reserved (no backend yet) |
| --- | --- | --- |
| Home | Chat/mailbox, changes (command journal), memory (qualified abilities), automations (queue) | Conversation DAG/graph, actual multi-turn branch model |
| Agents | Configured provider, provider settings, execution history | Agent lifecycle, teams, templates, streaming |
| Projects | Local workspace, qualified abilities, task queue | Repository/files/terminal/artifacts and isolated engineering execution |
| Automations | Active queue, bounded training/specification, history | Scheduled, workflows, triggers |
| Settings | Providers, plugins, storage, appearance, diagnostics | Accounts, tools/MCP, permission administration, release UI |

Reserved views are explicitly labeled as not connected when opened. In particular
this is not yet a replacement for the official Codex engineering agent; the
existing approved provider adapter cannot be upgraded into arbitrary shell/file
execution through plugin data. No live provider calls are part of the tests.

### Hot reload: UI/behavior modules

Five default module manifests are built into the Rust core. A local authorized
operator or agent can inspect them and install a new manifest through the same
CLI it already uses against ExoDisk:

```powershell
$root = "$env:USERPROFILE\Exodex\Exodex.exodisk"
& .\Exodex-core.exe disk-module-status $root
Get-Content -Raw .\home-v2.tsv | & .\Exodex-core.exe disk-module-install $root
```

Manifest is strict UTF-8 TSV (actual TAB separators):

```text
EXODEX-MODULE-1
module	home
revision	2
view	chat	Chat workspace	chat	send,ask,qualify
view	memory	Learned abilities	abilities	
```

Only the known five roots, bounded view IDs/labels/count and known view kinds
and capabilities are accepted. Module manifests cannot introduce executable
paths, expand provider authorization or add arbitrary shell commands. A
revision is immutable and monotonically increasing; rollback requires a new
revision with the older contents. The host polls modules separately from disk
state, applies only changed revisions, and retains other view selections,
message selection and drafts. This also means the operator can independently
reconfigure allowed view actions without recompiling. A bad update is rejected
before publication; if discovery detects corrupt disk input the host retains
its last validated module snapshot and displays the error under diagnostics.
The app provides a local manifest editor in Settings / Plugins.

### Hot swap: executable worker components

The native host starts an isolated CLI process per service request, not a
linked Rust library. It resolves a versioned worker at each invocation.
Default workers all use the packaged `Exodex-core.exe`. An authorized local
release installer may stage and verify a protocol-compatible new worker
in the application directory's `workers/` directory. Roles are fixed:
`mailbox` (state/message), `commands` (enqueue/pump), `providers` (provider
configuration), `modules` (module registry). To activate e.g. modules
generation 000002, stage `workers/Exodex-core-modules-r000002.exe`, verify
its build provenance/checksum and isolated smoke against a test disk, then
atomically publish `workers/modules.active` containing only `000002\n`.
The next invocation uses the new executable; other roles and already running
children keep their generation. Keep old files until running children finish.
Missing/invalid selections fail closed. Selectors are trusted install-side
files, never controlled by model output, ExoDisk commands or module manifests.
This is a local trusted deployment boundary, not sandboxing or signed update
distribution. No native DLL unload, automatic code generation, or network
updater is claimed. Smoke uses a known binary copied to a versioned name to
verify actual route switching, not a new independently implemented engine.
