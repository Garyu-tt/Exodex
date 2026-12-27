# R002 contract draft — Conversation DAG and append-only journal

Status: **draft for agreement** (issue #3). Owner of this lane: Claude. Not integrated, not reviewed.
Reference prototype: [`prototypes/r002-dag`](../../prototypes/r002-dag) (C++20, synthetic data, no UI,
no network, no provider). The prototype exists to make the rules below testable; its API is not frozen.

## 1. Identity

- Every object has an opaque, model-independent ID chosen by the writer: conversation, branch, event,
  checkpoint (an event), participant, artifact. A retry reuses the same ID.
- IDs carry no meaning for the store. Distinct C++ types per kind prevent mixing them.
- `ParticipantId` is owned by #4. This lane treats it as opaque and only requires it to be stable and
  non-empty. Model, provider and agent configuration are not part of identity.

## 2. Event envelope (immutable source event)

| Field | Set by | Notes |
| --- | --- | --- |
| `id` | writer | unique in the store |
| `conversation`, `branch` | writer | |
| `parents` | writer | `[]` for Root; `[x]` for Fork (x anywhere in the conversation); `[head]` for ordinary events; `[targetHead, source...]` for Merge |
| `kind` | writer | Root, Message, Fork, Merge, Checkpoint, Revert, CherryPick, Archive, Restore, Claim |
| `author` | writer | ParticipantId |
| `requestId` | writer | idempotency key, unique per author |
| `payload` | writer | opaque; the chat content model belongs to #1 |
| `refs` | writer | provenance for Revert/CherryPick (source events) |
| `claim` | writer | `{key, value, verified}`; only on Claim events |
| `revision` | store | logical per-branch revision (1, 2, ...) |
| `journalOffset` | store | physical position; never used as identity or order across branches |

Logical revisions and physical offsets are separate: a compaction or a different backend may move
records without changing any ID or revision.

## 3. Write rules

All writes go through one `submit(event)`; operations are event kinds, not separate mutators.

1. Same `id` and same content → `Duplicate` (accepted, no new record). Same `id`, different content → `IdConflict`.
2. Same `(author, requestId)` with a new `id` → `IdConflict` (the client must not regenerate IDs on retry).
3. Every parent and ref must already exist in the same conversation; self-reference and forward
   references are `UnknownParent`. Acyclicity follows by construction; history can never be rewritten.
4. `parents[0]` of a non-Root, non-Fork event must be the branch's current head, otherwise `StaleHead`.
   This is the optimistic concurrency rule: concurrent writers re-read the head and retry, no update is lost.
5. Fork creates a new branch; the parent branch is never mutated by its children.
6. Merge is a new event on the target; sources keep their heads and full history. Each source parent
   must not already be in the target's history (no no-op edges). A source parent may be a branch head
   or an earlier event of that branch ("merge up to here").
7. Revert only references events in the branch's own history and deletes nothing. Reverting a Revert
   (un-revert) is rejected until its semantics are agreed.
   CherryPick only references events not yet in the branch's history and keeps provenance in `refs`.
8. Archive blocks writes except Restore; history stays reachable and can be forked from.
9. After a failed journal write the store cuts the partial record back and refuses further writes until
   reopened, so no record is ever appended after a partial one.

Statuses: Ok, Duplicate, IdConflict, UnknownParent, UnknownBranch, BranchExists, StaleHead, Archived,
Invalid, IoError.

## 4. Persistence

- One durable writer per journal: the store takes an exclusive, non-blocking lock before reading;
  a second handle or process is rejected (`JournalError`). In-process threads share one store.
  POSIX `flock` in this prototype; other platforms refuse to open a journal until a lock exists there.
- Append-only journal, frame `[magic][length][body crc32][header crc32][record]`, little endian,
  versioned record format. The header CRC makes the length trustworthy.
- A write becomes visible only after its frame is written and flushed (optional `fsync` per record).
  After a failed write the partial frame is cut back and the store refuses writes until reopened.
- Startup replays records through the same validation as live writes, and `submit` checks the same
  domain (for example the event kind range), so nothing is accepted that replay would reject.
- Only a **demonstrably incomplete tail** (partial header, or verified header whose body runs past the
  end of the file) is truncated, after its bytes are preserved in an evidence file.
- A damaged header anywhere, a complete record with a bad checksum (also the final one: a bad CRC is
  not proof of an unacknowledged write), or a checksummed record that fails decoding or validation
  **fail closed**: the store refuses to open and the file is not modified. A damaged final record can
  be removed only by explicit operator repair (`repairCorruptTail`), which also preserves evidence.
- Replay is deterministic: the same journal gives the same digest.
- Snapshots and compaction are later work and must preserve IDs, revisions and provenance.

## 5. Read side (projections of one model)

- **Explorer**: branches of a conversation with parent branch, base event, head, revision, archived.
- **Chat**: first-parent history of a branch head, including inherited context from the parent
  branch, with reverted events marked, not removed.
- **Graph**: significant events only (Root, Fork, Merge, Checkpoint, Revert, CherryPick, Archive,
  Restore); message chains are collapsed into edges. This is a plain structure; the ExoUI
  `GraphDocument` adapter is a consumer-side projection and the domain model does not depend on ExoUI.
- **Compare**: events reachable from branch A but not from branch B.
- **Merge preview**: bound to the exact target head and the exact source event IDs that the Merge event
  must carry (a moved head reports `StaleHead`). Lists additions from sources, semantic conflicts (same
  claim key, different value, against the target or between sources) and unverified claims.
  Independent of any file or Git conflict. A conversation merge never touches Git.

## 6. To agree with other lanes before broad implementation

- **#1 (interface/ExoUI)**: projection shapes above; which kinds count as "significant" at normal zoom;
  whether Graph needs layered DAG layout from ExoUI (candidate generic ExoUI enhancement, coordinated separately).
  From the #1 review (PR #8): a coherent read snapshot token shared by tree, chat and graph; a paged
  timeline with a logical cursor (physical offsets never become cursors); the source event ID kept behind
  every collapsed node and edge, with typed relations and conflict references on the consumer side;
  navigable provenance for merged source-only history beyond first-parent chat; no client-side ACL inference.
- **#4 (communication)**: ParticipantId format and lifetime; whether the message envelope from #4 wraps
  this event or references it by ID; idempotency key scope (per author vs per request channel).
- **#5 (tasks/automation)**: task result events and their IDs as fork/merge sources.
- **Access boundaries**: per-branch ACL is required by the architecture; this draft has no ACL yet.
  Proposed: ACL is checked at the store boundary on submit and on every projection, never inferred from
  a peer message.

## 7. Not in this draft

Bounded active context, compression with original reconstruction, retrieval/correction, the optional
Noosphere adapter, ACL, snapshots. These follow after the envelope and projections are agreed.
