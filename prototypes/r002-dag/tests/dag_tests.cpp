// SPDX-License-Identifier: MIT
// R002 acceptance tests on synthetic data (docs/architecture.md §4, issue #3).
#include <exodex/dag.hpp>

#include <atomic>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using namespace exodex::dag;
namespace fs = std::filesystem;

static int failures = 0, checks = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++checks;                                                                   \
        if (!(cond)) {                                                              \
            ++failures;                                                             \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
        }                                                                           \
    } while (0)

namespace {
const ConversationId C{"conv-synthetic-1"};
const ParticipantId Human{"participant:synthetic-human"};
const ParticipantId AgentA{"participant:synthetic-agent-a"};
const ParticipantId AgentB{"participant:synthetic-agent-b"};

Event ev(std::string id, std::string branch, std::vector<std::string> parents, EventKind kind,
         ParticipantId author, std::string payload = {}) {
    Event e;
    e.id = {id};
    e.conversation = C;
    e.branch = {branch};
    for (auto& p : parents) e.parents.push_back({p});
    e.kind = kind;
    e.author = author;
    e.requestId = "req-" + id;
    e.payload = std::move(payload);
    return e;
}
Event claim(std::string id, std::string branch, std::string parent, ParticipantId who, std::string key,
            std::string value, bool verified) {
    auto e = ev(id, branch, {parent}, EventKind::Claim, who);
    e.claim = Claim{key, value, verified};
    return e;
}
Status put(Store& s, Event e) { return s.submit(std::move(e)).status; }

fs::path tempJournal(const char* name) {
    auto p = fs::temp_directory_path() / (std::string("exodex-r002-") + name + "-" +
                                          std::to_string(std::rand()) + ".journal");
    fs::remove(p);
    return p;
}

// Builds: main: root - m1 - m2 ; fork A from m1 ; fork B from m1
void seed(Store& s) {
    CHECK(put(s, ev("root", "main", {}, EventKind::Root, Human, "start")) == Status::Ok);
    CHECK(put(s, ev("m1", "main", {"root"}, EventKind::Message, Human, "question")) == Status::Ok);
    CHECK(put(s, ev("m2", "main", {"m1"}, EventKind::Message, AgentA, "answer on main")) == Status::Ok);
    CHECK(put(s, ev("fa", "branch-a", {"m1"}, EventKind::Fork, AgentA)) == Status::Ok);
    CHECK(put(s, ev("fb", "branch-b", {"m1"}, EventKind::Fork, AgentB)) == Status::Ok);
}

void testTwoIndependentForks() {
    Store s;
    seed(s);
    CHECK(put(s, ev("a1", "branch-a", {"fa"}, EventKind::Message, AgentA, "A work")) == Status::Ok);
    CHECK(put(s, ev("b1", "branch-b", {"fb"}, EventKind::Message, AgentB, "B work")) == Status::Ok);
    // Parent branch head unchanged by children.
    CHECK(s.branch({"main"})->head == EventId{"m2"});
    CHECK(s.branch({"branch-a"})->base == EventId{"m1"});
    CHECK(s.branch({"branch-a"})->parentBranch == BranchId{"main"});
    // Inherited context: chat of A shows root, m1 (from main), fork, a1; not m2, not b1.
    auto chatA = s.chat({"branch-a"});
    CHECK(chatA.size() == 4);
    CHECK(chatA[1].id == EventId{"m1"} && chatA[1].branch == BranchId{"main"});
    CHECK(chatA.back().id == EventId{"a1"});
    auto onlyA = s.onlyIn({"branch-a"}, {"branch-b"});
    CHECK(onlyA.size() == 2); // fa, a1
    CHECK(s.onlyIn({"main"}, {"branch-a"}) == std::vector<EventId>{EventId{"m2"}});
    // A branch cannot be forked twice under the same ID.
    CHECK(put(s, ev("fa2", "branch-a", {"m2"}, EventKind::Fork, AgentA)) == Status::BranchExists);
}

void testMergeRetainsSourcesAndReportsConflicts() {
    Store s;
    seed(s);
    CHECK(put(s, claim("ca", "branch-a", "fa", AgentA, "build.status", "green", true)) == Status::Ok);
    CHECK(put(s, claim("cb", "branch-b", "fb", AgentB, "build.status", "red", false)) == Status::Ok);
    CHECK(put(s, claim("cm", "main", "m2", Human, "design.choice", "dag-journal", true)) == Status::Ok);
    const auto preview = s.previewMerge({"main"}, {{"branch-a"}, {"branch-b"}});
    CHECK(preview.additions.size() == 4); // fa, fb, ca, cb
    CHECK(preview.conflicts.size() == 1);
    CHECK(preview.conflicts.size() == 1 && preview.conflicts[0].key == "build.status");
    CHECK(preview.unverifiedClaims == std::vector<EventId>{EventId{"cb"}});

    const auto headA = s.branch({"branch-a"})->head, headB = s.branch({"branch-b"})->head;
    CHECK(put(s, ev("merge1", "main", {"cm", "ca", "cb"}, EventKind::Merge, Human)) == Status::Ok);
    // Sources untouched, their history still complete.
    CHECK(s.branch({"branch-a"})->head == headA);
    CHECK(s.branch({"branch-b"})->head == headB);
    CHECK(s.reachable({"merge1"}).count({"ca"}) == 1);
    CHECK(s.reachable({"merge1"}).count({"cb"}) == 1);
    // Graph shows significant events only, with merge parents collapsed.
    const auto g = s.graph(C);
    CHECK(g.nodes.size() == 4); // root, fa, fb, merge1
    int mergeIn = 0;
    for (const auto& e : g.edges) if (e.target == EventId{"merge1"}) ++mergeIn;
    CHECK(mergeIn == 3); // root (via main chain), fa, fb
    // Merge requires at least two parents and cannot be stale.
    CHECK(put(s, ev("merge2", "main", {"merge1"}, EventKind::Merge, Human)) == Status::Invalid);
    CHECK(put(s, ev("merge3", "main", {"cm", "ca"}, EventKind::Merge, Human)) == Status::StaleHead);
}

void testCycleAndReferenceRejection() {
    Store s;
    seed(s);
    CHECK(put(s, ev("self", "main", {"self"}, EventKind::Message, Human)) == Status::UnknownParent);
    CHECK(put(s, ev("x1", "main", {"future"}, EventKind::Message, Human)) == Status::UnknownParent);
    // Re-submitting an existing ID with different parents cannot rewrite history into a cycle.
    auto rewrite = ev("m1", "main", {"m2"}, EventKind::Message, Human, "question");
    CHECK(put(s, rewrite) == Status::IdConflict);
    CHECK(put(s, ev("dup", "main", {"m2", "m2"}, EventKind::Merge, Human)) == Status::Invalid);
    auto other = ev("root2", "main", {}, EventKind::Root, Human);
    other.conversation = {"conv-synthetic-2"};
    CHECK(put(s, other) == Status::BranchExists);
    auto cross = ev("x2", "main2", {"m1"}, EventKind::Fork, Human);
    cross.conversation = {"conv-synthetic-2"};
    CHECK(put(s, cross) == Status::Invalid); // parent from another conversation
}

void testIdempotencyAndStaleHead() {
    Store s;
    seed(s);
    auto e = ev("m3", "main", {"m2"}, EventKind::Message, Human, "hi");
    CHECK(put(s, e) == Status::Ok);
    CHECK(put(s, e) == Status::Duplicate);
    CHECK(s.size() == 6);
    auto regenerated = e;
    regenerated.id = {"m3-retry-new-id"};
    CHECK(put(s, regenerated) == Status::IdConflict); // same request key, different event
    CHECK(put(s, ev("m4", "main", {"m2"}, EventKind::Message, Human)) == Status::StaleHead);
}

void testRevertCherryPickArchive() {
    Store s;
    seed(s);
    CHECK(put(s, ev("a1", "branch-a", {"fa"}, EventKind::Message, AgentA, "useful")) == Status::Ok);
    auto rv = ev("rv", "main", {"m2"}, EventKind::Revert, Human);
    rv.refs = {{"m2"}};
    CHECK(put(s, rv) == Status::Ok);
    auto chat = s.chat({"main"});
    CHECK(chat.size() == 4 && chat[2].id == EventId{"m2"} && chat[2].reverted);
    auto badRevert = ev("rv2", "main", {"rv"}, EventKind::Revert, Human);
    badRevert.refs = {{"a1"}}; // not in main's history
    CHECK(put(s, badRevert) == Status::Invalid);
    auto cp = ev("cp", "main", {"rv"}, EventKind::CherryPick, Human, "useful");
    cp.refs = {{"a1"}};
    CHECK(put(s, cp) == Status::Ok);
    CHECK(s.event({"a1"})->branch == BranchId{"branch-a"}); // source unchanged
    CHECK(put(s, ev("arc", "branch-b", {"fb"}, EventKind::Archive, AgentB)) == Status::Ok);
    CHECK(put(s, ev("b1", "branch-b", {"arc"}, EventKind::Message, AgentB)) == Status::Archived);
    CHECK(put(s, ev("res", "branch-b", {"arc"}, EventKind::Restore, AgentB)) == Status::Ok);
    CHECK(put(s, ev("b2", "branch-b", {"res"}, EventKind::Message, AgentB)) == Status::Ok);
    CHECK(s.reachable({"b2"}).count({"fb"}) == 1); // archive kept full history
}

void testConcurrentAppendNoLostUpdates() {
    const auto path = tempJournal("concurrent");
    constexpr int kThreads = 8, kEach = 200;
    {
        Store s({path, false});
        CHECK(put(s, ev("root", "main", {}, EventKind::Root, Human)) == Status::Ok);
        std::atomic<int> stale{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                const ParticipantId who{"participant:synthetic-worker-" + std::to_string(t)};
                for (int i = 0; i < kEach; ++i) {
                    for (;;) { // optimistic retry: read head, append, retry on StaleHead
                        Event e;
                        e.id = {"w" + std::to_string(t) + "-" + std::to_string(i)};
                        e.conversation = C;
                        e.branch = {"main"};
                        e.parents = {s.branch({"main"})->head};
                        e.author = who;
                        e.requestId = e.id.value;
                        const auto st = s.submit(e).status;
                        if (st == Status::Ok) break;
                        if (st != Status::StaleHead) { std::abort(); }
                        ++stale;
                    }
                }
            });
        }
        for (auto& th : threads) th.join();
        CHECK(s.size() == 1 + kThreads * kEach);
        CHECK(s.chat({"main"}).size() == static_cast<std::size_t>(1 + kThreads * kEach));
        CHECK(s.branch({"main"})->revision == static_cast<std::uint64_t>(1 + kThreads * kEach));
        std::cout << "  concurrent: " << kThreads << "x" << kEach << " appends, " << stale.load()
                  << " stale-head retries\n";
    }
    Store reopened({path, false});
    CHECK(reopened.size() == 1 + kThreads * kEach);
    CHECK(reopened.recoveredTruncatedBytes() == 0);
    fs::remove(path);
}

void testCrashReplayIdempotency() {
    const auto path = tempJournal("crash");
    std::uint64_t digest = 0;
    std::uintmax_t cleanSize = 0;
    {
        Store s({path, true});
        seed(s);
        CHECK(put(s, claim("ca", "branch-a", "fa", AgentA, "k", "v", true)) == Status::Ok);
        CHECK(put(s, ev("m3", "main", {"m2"}, EventKind::Message, Human, "before crash")) == Status::Ok);
        digest = s.digest();
    }
    cleanSize = fs::file_size(path);
    // Torn write: a partial record header + body after the last acknowledged record.
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        const char torn[] = {0x40, 0x00, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x01, 0x02};
        out.write(torn, sizeof torn);
    }
    {
        Store s({path, true});
        CHECK(s.recoveredTruncatedBytes() == 10);
        CHECK(fs::file_size(path) == cleanSize);
        CHECK(s.digest() == digest); // deterministic replay
        // Client retries the last request after the crash: no duplicate record.
        CHECK(put(s, ev("m3", "main", {"m2"}, EventKind::Message, Human, "before crash")) == Status::Duplicate);
        CHECK(fs::file_size(path) == cleanSize);
        CHECK(put(s, ev("m4", "main", {"m3"}, EventKind::Message, Human, "after crash")) == Status::Ok);
        digest = s.digest();
    }
    // Bit rot inside the last record's payload: still decodable, so only the CRC
    // can reject it. The record is truncated and earlier state stays intact.
    {
        std::string bytes;
        {
            std::ifstream in(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), {});
        }
        const auto at = bytes.rfind("after crash");
        CHECK(at != std::string::npos);
        std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(static_cast<std::streamoff>(at));
        f.put('A');
    }
    {
        Store s({path, true});
        CHECK(s.recoveredTruncatedBytes() > 0);
        CHECK(!s.event({"m4"}).has_value());
        CHECK(s.event({"m3"}).has_value());
        CHECK(s.branch({"main"})->head == EventId{"m3"});
    }
    {
        Store x({path, true});
        Store y({path, true});
        CHECK(x.digest() == y.digest()); // two replays of the same journal agree
        CHECK(x.digest() != digest);     // m4 was not acknowledged as durable after corruption
    }
    fs::remove(path);
}

void testInteriorCorruptionFailsClosed() {
    const auto path = tempJournal("interior");
    {
        Store s({path, false});
        seed(s);
        CHECK(put(s, ev("m3", "main", {"m2"}, EventKind::Message, Human, "middle record")) == Status::Ok);
        CHECK(put(s, ev("m4", "main", {"m3"}, EventKind::Message, Human, "acknowledged later")) == Status::Ok);
    }
    const auto size = fs::file_size(path);
    {
        std::string bytes;
        {
            std::ifstream in(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), {});
        }
        const auto at = bytes.find("middle record");
        CHECK(at != std::string::npos);
        std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(static_cast<std::streamoff>(at));
        f.put('M');
    }
    bool threw = false;
    try {
        Store s({path, false});
    } catch (const JournalError& e) {
        threw = true;
        CHECK(e.offset > 0);
    }
    CHECK(threw);
    CHECK(fs::file_size(path) == size); // acknowledged m4 not truncated away
    fs::remove(path);
}

void testMonotonicRevisionsAndNoParentMutation() {
    Store s;
    seed(s);
    const auto mainBefore = *s.branch({"main"});
    const auto m1Before = *s.event({"m1"});
    std::uint64_t last = s.branch({"branch-a"})->revision;
    EventId head{"fa"};
    for (int i = 0; i < 20; ++i) {
        auto e = ev("ra" + std::to_string(i), "branch-a", {head.value}, EventKind::Message, AgentA);
        const auto r = s.submit(e);
        CHECK(r.status == Status::Ok && r.revision == last + 1);
        last = r.revision;
        head = e.id;
    }
    CHECK(s.branch({"main"})->head == mainBefore.head);
    CHECK(s.branch({"main"})->revision == mainBefore.revision);
    CHECK(s.event({"m1"})->sameContent(m1Before));
}

void testWriteFailureDoesNotPoisonJournal() {
    const auto path = tempJournal("iofail");
    std::uintmax_t good = 0;
    {
        Store s({path, false});
        seed(s);
        good = fs::file_size(path);
    }
    {
        StoreOptions o{path, false};
        o.testWriteLimit = good + 7; // next record is cut after 7 bytes
        Store s(o);
        CHECK(put(s, ev("m3", "main", {"m2"}, EventKind::Message, Human, "lost")) == Status::IoError);
        CHECK(s.failed());
        CHECK(!s.event({"m3"}).has_value());
        CHECK(s.branch({"main"})->head == EventId{"m2"});
        CHECK(fs::file_size(path) == good); // partial record removed
        CHECK(put(s, ev("m4", "main", {"m2"}, EventKind::Message, Human, "after failure")) == Status::IoError);
        CHECK(fs::file_size(path) == good);
    }
    {
        Store s({path, false}); // must open cleanly: no partial frame behind live data
        CHECK(s.recoveredTruncatedBytes() == 0);
        CHECK(s.size() == 5);
        CHECK(put(s, ev("m3", "main", {"m2"}, EventKind::Message, Human, "retry")) == Status::Ok);
    }
    {
        Store s({path, false});
        CHECK(s.event({"m3"}).has_value() && s.event({"m3"})->payload == "retry");
    }
    fs::remove(path);
}

void testMergeAndRevertEdgeRules() {
    Store s;
    seed(s);
    CHECK(put(s, ev("a1", "branch-a", {"fa"}, EventKind::Message, AgentA)) == Status::Ok);
    CHECK(put(s, ev("a2", "branch-a", {"a1"}, EventKind::Message, AgentA)) == Status::Ok);
    // A parent already in the target's history is a no-op edge.
    CHECK(put(s, ev("mAnc", "main", {"m2", "m1"}, EventKind::Merge, Human)) == Status::Invalid);
    // Merging up to an intermediate source event is allowed ("merge up to here").
    CHECK(put(s, ev("mMid", "main", {"m2", "a1"}, EventKind::Merge, Human)) == Status::Ok);
    CHECK(s.reachable({"mMid"}).count({"a2"}) == 0);
    auto rv = ev("rv", "main", {"mMid"}, EventKind::Revert, Human);
    rv.refs = {{"m2"}};
    CHECK(put(s, rv) == Status::Ok);
    auto rr = ev("rr", "main", {"rv"}, EventKind::Revert, Human);
    rr.refs = {{"rv"}};
    CHECK(put(s, rr) == Status::Invalid); // un-revert not defined yet
    // An archived branch stays readable and can be forked from.
    CHECK(put(s, ev("arc", "branch-a", {"a2"}, EventKind::Archive, AgentA)) == Status::Ok);
    CHECK(put(s, ev("fa2", "branch-a2", {"a2"}, EventKind::Fork, AgentA)) == Status::Ok);
}

void testProjectionsShareIds() {
    Store s;
    seed(s);
    CHECK(put(s, ev("cp1", "branch-a", {"fa"}, EventKind::Checkpoint, AgentA, "milestone")) == Status::Ok);
    const auto explorer = s.branches(C);
    CHECK(explorer.size() == 3);
    const auto chat = s.chat({"branch-a"});
    const auto g = s.graph(C);
    bool inChat = false, inGraph = false, inExplorer = false;
    for (const auto& l : chat) inChat |= l.id == EventId{"cp1"};
    for (const auto& n : g.nodes) inGraph |= n.id == EventId{"cp1"};
    for (const auto& b : explorer) inExplorer |= b.head == EventId{"cp1"};
    CHECK(inChat && inGraph && inExplorer);
}
} // namespace

int main() {
    std::srand(static_cast<unsigned>(std::time(nullptr)));
    testTwoIndependentForks();
    testMergeRetainsSourcesAndReportsConflicts();
    testCycleAndReferenceRejection();
    testIdempotencyAndStaleHead();
    testRevertCherryPickArchive();
    testConcurrentAppendNoLostUpdates();
    testCrashReplayIdempotency();
    testProjectionsShareIds();
    testInteriorCorruptionFailsClosed();
    testMonotonicRevisionsAndNoParentMutation();
    testWriteFailureDoesNotPoisonJournal();
    testMergeAndRevertEdgeRules();
    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
