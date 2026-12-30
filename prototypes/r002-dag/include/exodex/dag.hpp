// SPDX-License-Identifier: MIT
// Exodex R002 contract prototype: conversation DAG and append-only journal.
// Synthetic-data reference model for the contract in docs/contracts/r002-conversation-dag.md.
// No UI, no network, no provider. Not an integrated Exodex component.
#pragma once

#include <compare>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace exodex::dag {

// Opaque, model-independent identifiers. Chosen by the writer, so that a retry
// carries the same ID. The store never derives meaning from the text.
template <class Tag>
struct Id {
    std::string value;
    auto operator<=>(const Id&) const = default;
    bool empty() const noexcept { return value.empty(); }
};
struct ConversationTag;
struct BranchTag;
struct EventTag;
struct ParticipantTag; // owned by #4 (Agent Communication Fabric); opaque here
using ConversationId = Id<ConversationTag>;
using BranchId = Id<BranchTag>;
using EventId = Id<EventTag>;
using ParticipantId = Id<ParticipantTag>;

enum class EventKind : std::uint8_t {
    Root = 1,       // creates conversation and its first branch; no parents
    Message = 2,    // ordinary content on a branch
    Fork = 3,       // first event of a new branch; one parent anywhere in the conversation
    Merge = 4,      // parents[0] = target head, parents[1..] = source heads; sources untouched
    Checkpoint = 5, // named, significant point
    Revert = 6,     // marks refs as reverted; nothing is deleted
    CherryPick = 7, // copies refs' content into this branch with provenance
    Archive = 8,
    Restore = 9,
    Claim = 10,     // a typed statement (key/value) used for semantic conflict detection
};

struct Claim {
    std::string key, value;
    bool verified{};
    bool operator==(const Claim&) const = default;
};

// Immutable source event. `revision` and `journalOffset` are assigned by the
// store: logical per-branch revision vs physical position; callers never set them.
struct Event {
    EventId id;
    ConversationId conversation;
    BranchId branch;
    std::vector<EventId> parents;
    EventKind kind{EventKind::Message};
    ParticipantId author;
    std::string requestId; // idempotency key, unique per author
    std::string payload;   // opaque content (content model belongs to the chat layer)
    std::vector<EventId> refs; // provenance: sources of revert / cherry-pick
    std::optional<Claim> claim;

    std::uint64_t revision{};
    std::uint64_t journalOffset{};

    // Content equality used for idempotency (ignores store-assigned fields).
    bool sameContent(const Event& other) const;
};

struct Branch {
    BranchId id;
    ConversationId conversation;
    EventId base;         // fork parent (empty for the root branch)
    BranchId parentBranch;
    EventId head;
    std::uint64_t revision{};
    bool archived{};
};

enum class Status {
    Ok,
    Duplicate,     // same event or same (author, requestId) with same content: no-op
    IdConflict,    // ID or idempotency key reused with different content
    UnknownParent, // includes any attempt to reference self or a not-yet-existing event
    UnknownBranch,
    BranchExists,
    StaleHead,     // parents[0] is not the branch's current head (optimistic concurrency)
    Archived,
    Invalid,
    IoError,
};
const char* toString(Status) noexcept;

struct Result {
    Status status{Status::Invalid};
    EventId id;
    std::uint64_t revision{};
    bool accepted() const noexcept { return status == Status::Ok || status == Status::Duplicate; }
};

// Read-side projections. Explorer, chat and graph are views of the same store.
struct ChatLine {
    EventId id;
    BranchId branch; // branch where the event was written (inherited context shows parent's)
    EventKind kind;
    ParticipantId author;
    std::string payload;
    bool reverted{};
};
struct GraphNode {
    EventId id;
    BranchId branch;
    EventKind kind;
};
struct GraphEdge {
    EventId source, target; // source is the earlier (parent) significant node
};
struct GraphProjection {
    std::vector<GraphNode> nodes;
    std::vector<GraphEdge> edges;
};
struct ClaimConflict {
    std::string key;
    // `targetEvent` is the claim already visible when `sourceEvent` is considered:
    // a target claim, or an earlier source's claim when two sources disagree.
    EventId targetEvent, sourceEvent;
    std::string targetValue, sourceValue;
};
struct MergePreview {
    // Ok, StaleHead (target head moved), UnknownBranch, UnknownParent or Invalid
    // (a source event is outside the conversation or already in the target).
    Status status{Status::Invalid};
    EventId targetHead;               // the exact head this preview is bound to
    std::vector<EventId> sources;     // the exact source events a Merge must name
    std::vector<EventId> additions;       // events in sources not reachable from target
    std::vector<ClaimConflict> conflicts; // semantic, independent of any file/Git conflict
    std::vector<EventId> unverifiedClaims;
};

// Thrown when a journal cannot be replayed safely: a corrupt or invalid record is
// followed by more data (interior corruption) or a checksummed record fails
// validation. The file is left untouched; nothing is truncated or rewritten.
struct JournalError : std::runtime_error {
    JournalError(const std::string& what, std::uint64_t offset)
        : std::runtime_error(what), offset(offset) {}
    std::uint64_t offset;
};

struct StoreOptions {
    std::filesystem::path journal; // empty: memory only
    bool fsync{};                  // durability on each accepted record
    // Explicit operator repair: a complete but corrupt *final* record is moved to
    // an evidence file and truncated instead of failing closed. Off by default.
    bool repairCorruptTail{};
    // Test-only fault injection: total journal bytes that writes may reach; a record
    // crossing the limit is written partially and the write fails.
    std::optional<std::uint64_t> testWriteLimit;
};

class Store {
public:
    explicit Store(StoreOptions options = {});
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // Validates and, if accepted, appends to the journal before it becomes visible.
    Result submit(Event event);

    std::optional<Event> event(const EventId&) const;
    std::optional<Branch> branch(const BranchId&) const;
    std::vector<Branch> branches(const ConversationId&) const; // explorer projection
    std::vector<ChatLine> chat(const BranchId&) const;        // first-parent history
    GraphProjection graph(const ConversationId&) const;       // significant events only
    std::set<EventId> reachable(const EventId& head) const;
    // Compare: events reachable from a but not from b.
    std::vector<EventId> onlyIn(const BranchId& a, const BranchId& b) const;
    // Bound to an exact target head and exact source events, the same IDs a Merge
    // event must carry; a preview for a moved head reports StaleHead.
    MergePreview previewMerge(const BranchId& target, const EventId& expectedHead,
                              const std::vector<EventId>& sources) const;

    std::size_t size() const;
    std::uint64_t digest() const; // deterministic over accepted events and branch heads
    std::size_t recoveredTruncatedBytes() const noexcept { return truncated_; }
    // Where truncated bytes were preserved before truncation (empty if none).
    const std::filesystem::path& recoveryEvidence() const noexcept { return evidence_; }
    // After a failed journal write the store refuses further writes (IoError) until
    // reopened, so it never appends after a partially written record.
    bool failed() const;

private:
    Result validateLocked(const Event&) const;
    void applyLocked(Event&);
    std::set<EventId> reachableLocked(const EventId&) const;

    StoreOptions options_;
    mutable std::mutex mutex_;
    std::vector<EventId> order_;
    std::map<EventId, Event> events_;
    std::map<BranchId, Branch> branches_;
    std::map<std::pair<std::string, std::string>, EventId> requests_;
    std::set<ConversationId> conversations_;
    std::FILE* file_{};
    std::uint64_t fileSize_{};
    std::size_t truncated_{};
    std::filesystem::path evidence_;
    bool failed_{};
};

} // namespace exodex::dag
