# Exodex R001 — native interface design proposal

Design-only candidate for #1, not a functional UI or approval of a renderer. Start from the accepted ExoUI visual language, not a copied screenshot. Use the exact authorized ExoUI desktop candidate (initially #25 at 09c3abd4ce470fc8b1204d856c7a49240a53d714) after checking available improvements and ABI. The freestanding C input core on main and the C++ Widgets desktop branch are distinct contracts. Linux package/consumer success reported by Claude is useful but does not establish native Windows or hardware acceptance.

## 1. Layout and hierarchy

```
┌──────────────────────────────────────────────────────────────────────────┐
│ Exodex                     Current workspace · local       —  □  ×       │
├────────────┬─────────────────┬───────────────────────────┬──────────────┤
│ Home       │ SEARCH / +      │ Conversation     · branch │ Inspector    │
│ Agents     │ PINNED          │ Participants / workspace  │ (optional)   │
│ Projects   │ ▼ Projects      ├───────────────────────────┤              │
│ Automations│   ▼ Skrillex    │ Chat Graph Changes Memory │            ▸ │
│ Settings   │     ▶ GPU       │ Automations               │              │
│            │     ▸ CPU       ├───────────────────────────┤              │
│            │ ▼ Personal      │                           │              │
│            │ ▼ Research      │ Chat messages / graph    │              │
│            │ Archive          │ or selected nested view  │              │
│            │                  │                           │              │
│            │                  ├───────────────────────────┤              │
│            │                  │ Composer · Agent · Queue │              │
├────────────┴─────────────────┴───────────────────────────┴──────────────┤
│ Optional tool tray: Terminal · Logs · Artifacts · Tests                  │
├──────────────────────────────────────────────────────────────────────────┤
│ State: local / offline      Agents: N running       queued: N    health │
└──────────────────────────────────────────────────────────────────────────┘
```

Root rail contains exactly five entries (Home, Agents, Projects, Automations, Settings). Product activity and notification indicators are status signals, not extra destinations. Keep the ExoUI global and contextual nav/focus semantics. Root selection is separate from focused control. Optional properties and tool tray are collapsible, not new root tabs.

Initial proposed DIP budgets (tune against the pinned host and actual typography): rail 76 compact / 176 expanded; context 260 default (200–420); inspector 300 default (240–480); central content aim 480 minimum. At 1280–1600 DIP keep context and optionally inspector; below 1120 collapse inspector by default; below 920 collapse global labels; below 760 context becomes an overlay/sheet over central workspace, accessible by explicit toggle, with focus restored on dismissal. At very narrow widths maintain one central surface and never leave a clipped unreachable action. Use ExoUI responsive geometry instead of independent layout engine; thresholds are proposed not measured. At 100/125/150/175/200% scale keep target sizes, semantic labels, caret and hit alignment. Respect reduced motion.

## 2. Screen/state matrix

| Root | Context and nested views | Central primary view | Inspector/tray | Essential states |
| --- | --- | --- | --- | --- |
| Home | search, pinned, project/folder/conversation/branch tree, archive; Chat/Graph/Changes/Memory/Automations | virtualized timeline or graph; keep conversation/branch header | event provenance, branch comparison, artifact detail; logs/tests/terminal | no conversation, empty, offline, loading, running, paused, error, conflict, archived, read-only |
| Agents | Active, All, Teams, Templates, History | cards/table and selected agent/team | identity, provider capability, permissions, budget, queue, history | unavailable, ready, queued, running, waiting, stopped, failed, recovering, simulated |
| Projects | Overview, Repositories, Files, Tasks, Terminals, Artifacts, Project memory | project overview then selected repository/task/worktree | task ownership/dependencies, diff/test details | empty, dirty/clean, blocked, failed, missing repo, access denied |
| Automations | Scheduled, Active, Workflows, Triggers, History | runs/table or workflow canvas | node config, receipt, approval, budget, logs | scheduled, running, waiting, retry, paused, failed, cancelled, completed, blocked |
| Settings | Accounts, Providers, Models, Tools, MCP, Memory, Permissions, Execution nodes, Appearance, Hotkeys, Storage, Diagnostics, Updates | accessible settings sections and forms | capability or diagnostic detail | disconnected, connecting, supported, unsupported, denied, restart required, saved/error |

All data-empty screens offer a single meaningful next action with permission-appropriate availability. A connector explicitly reports disconnected/unsupported/unknown; never invent a live badge or successful transport. Distinguish desired state, observed state and request progress. No root changes when an inspector, graph node or workflow step opens.

## 3. Home interaction decisions
- Explorer row = logical project/folder/conversation/branch. Unread and activity are badges, not nested event items. Expansion and selection states independent; virtualized stable IDs and keyboard traversal. Search returns matching logical rows and permits context preview.
- Header always retains conversation label, active branch, participants, workspace, agent run state. Switch branch updates all views as one navigation transaction; do not fabricate or merge Git activity. Dirty draft stays associated with its branch; opening another branch does not send it.
- Timeline groups by author and message boundaries, displays role, model, time and state. Render partial stream in a dedicated message row, preserve stable event identity after commit. Attachments and tool receipts are separate expandable elements with accessible labels; collapsing logs does not remove evidence. Inputs support plain Markdown/code first; unsupported multimedia shows explicit fallback rather than broken render.
- Composer: default selected agent and authorized workspace; compact controls expand provider/model/reasoning/permission choices, capability gating suppresses unsupported options. Queue shows pending/sent/cancelled, and cancellation stops current execution without discarding conversation state. Critical actions require separately checked authority, not just enabled buttons. Preserve draft and queued input on loss of connection.
- Graph overview: aggregate messages into meaningful checkpoints and branch/merge events with deterministic IDs; select node updates inspector; explicit activation navigates timeline to source. Pan/zoom does not change selection. Use keyboard region entry/exit with cursor separate from activation. Large scenes virtualize/cull; collapse groups; highlight active branch and semantic conflicts. GraphView currently has a generic deterministic layout; a layered DAG layout is a separately reviewed reusable enhancement if measurements show need.
- Changes: conversation diff grouped by branch with source references and independently displayed Git diff evidence. Conflicts have statuses Unresolved/Resolved/Rejected and provenance. Merge preview lists accepted/contradicting claims; execute only authorized conversation operation. Offer separate explicit Git action if supported, never automatic Git mutation.
- Memory: show active/archived scope and derived facts with original source, version and status; display optional memory provider availability; no implicit mutation.
- Automation: conversation-scoped list with actual observed status, last receipt, trigger, next run if known; no separate top-level tab here. Global automation root remains distinct.

## 4. Product-side projection contract proposed for #3/#4

Implementation names are illustrative, not finalized ABI. Domains publish read-only versioned snapshots. The UI adapter maps these to ExoUI widgets and GraphDocument; only the product model owns IDs, permissions and operations. An application-level dispatcher accepts intents and responds with a new snapshot or typed error. Rendering and focus never execute a domain operation.

| Type | Required fields / invariants |
|---|---|
| WorkspaceView | workspaceId, revisionToken, connectivity/observed status, authorized capabilities, selected section and nested location |
| ConversationView | conversationId, branchId, checkpointId?, revisionToken, participants, title, execution status; separate from Git branch/ref |
| TreeRow | opaque stable rowId, parentRowId?, kind/project/folder/conversation/branch, label, flags, childCount/hasMore |
| TimelineItem | eventId, logical ordinal or stable cursor, participantId, model/profile display (redacted), eventKind, time, status, content summary, artifact/source refs |
| GraphNode/Edge | stable display nodeId tied to logical source IDs, from/to IDs, typed relation, version, groupId?, aggregate count, severity; no dependency on physical offsets |
| RunView | runId, agentId, conversation/branch/task refs, observed lifecycle, reason, budget info if authorized, pending commands |
| Capability | operation ID, supported / unsupported / unknown, effective permission, disabled reason; never derive authorization from UI |
| UiIntent | requestId, actorId, expected snapshot revision, operation, target IDs, validated arguments; execute outside the render loop, return typed rejection and update safely |

State persistence stores root/nested navigation, pane dimensions and collapsed states, scroll anchor and offset, selection/cursor, zoom/pan, stable IDs, draft by branch; no credential or private message body in layout settings. If backing IDs are gone, recover nearest authorized ancestor; stale intents fail rather than mutating current selection. Explicit toast/status reports success/failure and preserves user input. Separate immutable event history, logical revisions, and local UI state. Large views request paginated slices with monotonic stable cursors; avoid one widget per historical message.

## 5. Native acceptance matrix (before stable)
| ID | Scenario | Expected result / evidence |
| --- | --- | --- |
| UI01 | Cold start with local synthetic fixture | exactly five roots, Home selected; no network or auth required; capture actual host, fixture label |
| UI02 | keyboard Tab/arrows/Enter/Escape across rail, explorer, chat, inspector, nested tabs | focus moves independently; activation once; Back restores scope/selection |
| UI03 | shrink / expand / close inspector, different DPI and themes | no clipping/unreachable controls, same hit/caret transform, layout restored |
| UI04 | 10k/100k logical history items and 5k graph nodes fixture | bounded constructed rows/visible nodes, report CPU scene cost/RSS/latency separately from GPU/physical frames |
| UI05 | fork from message and switch branches | same selected branch across tree, chat, graph; parent preserved; drafts stay per branch |
| UI06 | merge preview and semantic conflict | source/parents retained; only explicit commit; no Git effect |
| UI07 | stream partial and then cancel/restart | stable event identity, partial shown correctly, no duplicate committed event, interrupted status not fabricated |
| UI08 | stale graph selection and permissions changed during navigation | revalidate operation; no activation on stale focus, typed rejection |
| UI09 | failed/disconnected provider or unsupported capability | truthful status; controls gated; offline local review remains available |
| UI10 | close/reopen state, changed model and workspace | pane, focus, scroll, graph and selected authorized branch restored; no credentials in layout file |
| UI11 | active two agents and queued messages | distinct identities/queues/runs, no wake-all triggered by render, paused one does not stop other |
| UI12 | research sandbox preview | clear simulated/real labels, budget and stop controls; no external effects by default |

UI01–04 are first native-shell gate. UI05–12 require later model/runtime slices; prototype may demonstrate clearly labeled synthetic transitions but this does not qualify actual persistence, concurrency, security, or providers.

## 6. Implementation sequence / ownership
- #1: review this design, screen/intent contracts and precise ExoUI dependency/host availability; validate against current upstream and Companion reference.
- #2: implement shell on agreed pin; one native executable with a synthetic deterministic model; use real library even if dependency access prevents public CI build. Verify public CI without private source exposure. Capture actual Windows presented frames only where authorized.
- #3 (Claude declared): domain conversation model and persistence, independent of ExoUI; align IDs/revisions/projections before UI binding.
- #4/#5/#6: execution/queue/task/providers are later independent contracts; no network or execution capability merely because an illustrative button exists.
- #7: isolate research room UI and experiments after communications and control boundaries are qualified.

No real code or physical verification claimed in this design document. Review and independently test each actual implementation revision.
