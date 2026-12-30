// SPDX-License-Identifier: MIT
#include <exodex/dag.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <system_error>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#define EXODEX_POSIX 1
#endif

namespace exodex::dag {
namespace {

// ---- serialization (store-assigned fields are never persisted; replay recomputes them)
void putU32(std::string& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xffu));
}
void putStr(std::string& out, const std::string& s) {
    putU32(out, static_cast<std::uint32_t>(s.size()));
    out += s;
}
struct Reader {
    const std::string& in;
    std::size_t pos{};
    bool ok{true};
    std::uint32_t u32() {
        if (in.size() - pos < 4) { ok = false; return 0; }
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[pos + i])) << (8 * i);
        pos += 4;
        return v;
    }
    std::uint8_t u8() {
        if (pos >= in.size()) { ok = false; return 0; }
        return static_cast<std::uint8_t>(in[pos++]);
    }
    std::string str() {
        const auto n = u32();
        if (!ok || in.size() - pos < n) { ok = false; return {}; }
        std::string s = in.substr(pos, n);
        pos += n;
        return s;
    }
};

constexpr std::uint8_t kFormat = 2;
// Frame: [magic][length][body crc32][header crc32 over the first 12 bytes][body].
// The header CRC makes the length trustworthy, so an incomplete tail can be told
// apart from a damaged header or a complete but corrupt record.
constexpr std::uint32_t kMagic = 0x314A5845u; // "EXJ1"
constexpr std::size_t kHeader = 16;

std::string encode(const Event& e) {
    std::string out;
    out.push_back(static_cast<char>(kFormat));
    out.push_back(static_cast<char>(e.kind));
    putStr(out, e.id.value);
    putStr(out, e.conversation.value);
    putStr(out, e.branch.value);
    putStr(out, e.author.value);
    putStr(out, e.requestId);
    putStr(out, e.payload);
    putU32(out, static_cast<std::uint32_t>(e.parents.size()));
    for (const auto& p : e.parents) putStr(out, p.value);
    putU32(out, static_cast<std::uint32_t>(e.refs.size()));
    for (const auto& r : e.refs) putStr(out, r.value);
    out.push_back(e.claim ? 1 : 0);
    if (e.claim) {
        putStr(out, e.claim->key);
        putStr(out, e.claim->value);
        out.push_back(e.claim->verified ? 1 : 0);
    }
    return out;
}

std::optional<Event> decode(const std::string& in) {
    Reader r{in};
    if (r.u8() != kFormat) return std::nullopt;
    Event e;
    const auto kind = r.u8();
    if (kind < 1 || kind > 10) return std::nullopt;
    e.kind = static_cast<EventKind>(kind);
    e.id.value = r.str();
    e.conversation.value = r.str();
    e.branch.value = r.str();
    e.author.value = r.str();
    e.requestId = r.str();
    e.payload = r.str();
    const auto np = r.u32();
    for (std::uint32_t i = 0; r.ok && i < np; ++i) e.parents.push_back({r.str()});
    const auto nr = r.u32();
    for (std::uint32_t i = 0; r.ok && i < nr; ++i) e.refs.push_back({r.str()});
    if (r.u8() == 1) {
        Claim c;
        c.key = r.str();
        c.value = r.str();
        c.verified = r.u8() == 1;
        e.claim = c;
    }
    if (!r.ok || r.pos != in.size()) return std::nullopt;
    return e;
}

std::uint32_t crc32(const std::string& data) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : data) c = table[(c ^ b) & 0xffu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void fnv(std::uint64_t& h, const std::string& s) {
    for (unsigned char b : s) { h ^= b; h *= 1099511628211ull; }
    h ^= 0xff; h *= 1099511628211ull;
}

bool validKind(EventKind k) {
    const auto v = static_cast<std::uint8_t>(k);
    return v >= 1 && v <= 10;
}

bool significant(EventKind k) { return k != EventKind::Message && k != EventKind::Claim; }

} // namespace

const char* toString(Status s) noexcept {
    switch (s) {
    case Status::Ok: return "Ok";
    case Status::Duplicate: return "Duplicate";
    case Status::IdConflict: return "IdConflict";
    case Status::UnknownParent: return "UnknownParent";
    case Status::UnknownBranch: return "UnknownBranch";
    case Status::BranchExists: return "BranchExists";
    case Status::StaleHead: return "StaleHead";
    case Status::Archived: return "Archived";
    case Status::Invalid: return "Invalid";
    case Status::IoError: return "IoError";
    }
    return "?";
}

bool Event::sameContent(const Event& o) const {
    return id == o.id && conversation == o.conversation && branch == o.branch && parents == o.parents &&
           kind == o.kind && author == o.author && requestId == o.requestId && payload == o.payload &&
           refs == o.refs && claim == o.claim;
}

static std::string frame(const std::string& body) {
    std::string rec;
    putU32(rec, kMagic);
    putU32(rec, static_cast<std::uint32_t>(body.size()));
    putU32(rec, crc32(body));
    putU32(rec, crc32(rec));
    return rec + body;
}

Store::Store(StoreOptions options) : options_(std::move(options)) {
    if (options_.journal.empty()) return;
#ifndef EXODEX_POSIX
    throw JournalError("journal: exclusive writer lock requires POSIX in this prototype", 0);
#else
    const int fd = ::open(options_.journal.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "open journal");
    // One durable writer per journal: a second handle or process is rejected
    // before it reads anything, so two writers can never interleave records.
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        throw JournalError("journal: held by another writer", 0);
    }
    auto fail = [&](const std::string& what, std::uint64_t at) {
        ::close(fd);
        throw JournalError(what, at);
    };
    std::string bytes;
    {
        std::array<char, 65536> buf{};
        ssize_t n;
        off_t at = 0;
        while ((n = ::pread(fd, buf.data(), buf.size(), at)) > 0) { bytes.append(buf.data(), static_cast<std::size_t>(n)); at += n; }
        if (n < 0) fail("journal: read failed", static_cast<std::uint64_t>(at));
    }
    // Replay through the same validation as live submits. Only a demonstrably
    // incomplete tail (partial header, or verified header whose body runs past
    // end of file) is truncated, after its bytes are preserved as evidence.
    // A damaged header, a complete record with a bad checksum (anywhere, also the
    // last one), or a checksummed record that fails validation fail closed and
    // leave the file untouched. The last case can be repaired only explicitly.
    std::size_t pos = 0;
    bool cutTail = false;
    while (pos < bytes.size()) {
        const std::size_t remain = bytes.size() - pos;
        if (remain < kHeader) { cutTail = true; break; }
        Reader hdr{bytes, pos};
        const auto magic = hdr.u32();
        const auto len = hdr.u32();
        const auto bodyCrc = hdr.u32();
        const auto headCrc = hdr.u32();
        if (magic != kMagic || crc32(bytes.substr(pos, 12)) != headCrc)
            fail("journal: damaged record header", pos);
        if (remain - kHeader < len) { cutTail = true; break; }
        const std::size_t end = pos + kHeader + len;
        const std::string body = bytes.substr(pos + kHeader, len);
        if (crc32(body) != bodyCrc) {
            if (end == bytes.size() && options_.repairCorruptTail) { cutTail = true; break; }
            fail("journal: complete record with bad checksum", pos);
        }
        auto e = decode(body);
        if (!e) fail("journal: checksummed record does not decode", pos);
        const auto v = validateLocked(*e);
        if (v.status != Status::Ok)
            fail(std::string("journal: replayed record rejected: ") + toString(v.status), pos);
        e->journalOffset = pos;
        applyLocked(*e);
        pos = end;
    }
    if (cutTail) {
        truncated_ = bytes.size() - pos;
        // Never overwrite earlier evidence: a later tail at the same offset gets
        // a new name (O_EXCL), so every truncated byte stays recoverable.
        int evfd = -1;
        for (int n = 0; n < 1000 && evfd < 0; ++n) {
            evidence_ = options_.journal;
            evidence_ += ".tail-" + std::to_string(pos) + (n ? "." + std::to_string(n) : std::string{});
            evfd = ::open(evidence_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            if (evfd < 0 && errno != EEXIST) break;
        }
        if (evfd < 0) fail("journal: could not create tail evidence; not truncating", pos);
        std::size_t written = 0;
        while (written < truncated_) {
            const auto n = ::write(evfd, bytes.data() + pos + written, truncated_ - written);
            if (n <= 0) break;
            written += static_cast<std::size_t>(n);
        }
        const bool ok = written == truncated_ && ::fsync(evfd) == 0;
        ::close(evfd);
        if (!ok) fail("journal: could not preserve tail evidence; not truncating", pos);
        if (::ftruncate(fd, static_cast<off_t>(pos)) != 0) fail("journal: truncate failed", pos);
    }
    file_ = ::fdopen(fd, "ab");
    if (!file_) fail("journal: fdopen failed", pos);
    fileSize_ = pos;
#endif
}

Store::~Store() {
    if (file_) std::fclose(file_);
}

Result Store::validateLocked(const Event& e) const {
    Result r{Status::Invalid, e.id, 0};
    if (e.id.empty() || e.conversation.empty() || e.branch.empty() || e.author.empty() || e.requestId.empty())
        return r;
    if (!validKind(e.kind)) return r; // same domain as decode() and replay
    if (auto it = events_.find(e.id); it != events_.end()) {
        r.status = it->second.sameContent(e) ? Status::Duplicate : Status::IdConflict;
        r.revision = it->second.revision;
        return r;
    }
    if (auto it = requests_.find({e.author.value, e.requestId}); it != requests_.end()) {
        const auto& prev = events_.at(it->second);
        // Same key, different event ID: the client re-generated an ID on retry. Not a duplicate.
        r.status = Status::IdConflict;
        r.id = prev.id;
        r.revision = prev.revision;
        return r;
    }
    std::set<EventId> seen;
    for (const auto& p : e.parents) {
        if (p == e.id) { r.status = Status::UnknownParent; return r; }
        auto it = events_.find(p);
        if (it == events_.end()) { r.status = Status::UnknownParent; return r; }
        if (it->second.conversation != e.conversation) return r;
        if (!seen.insert(p).second) return r;
    }
    for (const auto& ref : e.refs) {
        auto it = events_.find(ref);
        if (it == events_.end()) { r.status = Status::UnknownParent; return r; }
        if (it->second.conversation != e.conversation) return r;
    }
    if (e.claim.has_value() != (e.kind == EventKind::Claim)) return r;

    switch (e.kind) {
    case EventKind::Root:
        if (!e.parents.empty() || !e.refs.empty() || conversations_.count(e.conversation)) return r;
        if (branches_.count(e.branch)) { r.status = Status::BranchExists; return r; }
        r.status = Status::Ok;
        return r;
    case EventKind::Fork:
        if (e.parents.size() != 1 || !e.refs.empty()) return r;
        if (branches_.count(e.branch)) { r.status = Status::BranchExists; return r; }
        r.status = Status::Ok;
        return r;
    default: break;
    }

    auto bit = branches_.find(e.branch);
    if (bit == branches_.end()) { r.status = Status::UnknownBranch; return r; }
    const Branch& b = bit->second;
    if (b.conversation != e.conversation || e.parents.empty()) return r;
    if (e.parents[0] != b.head) { r.status = Status::StaleHead; return r; }
    if (b.archived && e.kind != EventKind::Restore) { r.status = Status::Archived; return r; }
    if (e.kind == EventKind::Merge) {
        if (e.parents.size() < 2) return r;
        // Every merged source must bring something: a parent already in the target's
        // history would be a no-op edge.
        const auto history = reachableLocked(b.head);
        for (std::size_t i = 1; i < e.parents.size(); ++i)
            if (history.count(e.parents[i])) return r;
    } else if (e.parents.size() != 1) {
        return r;
    }
    switch (e.kind) {
    case EventKind::Restore:
        if (!b.archived) return r;
        break;
    case EventKind::Revert: {
        if (e.refs.empty()) return r;
        const auto history = reachableLocked(b.head);
        for (const auto& ref : e.refs) {
            if (!history.count(ref)) return r; // only own history
            // Un-revert semantics are not defined yet; reject instead of guessing.
            if (events_.at(ref).kind == EventKind::Revert) return r;
        }
        break;
    }
    case EventKind::CherryPick: {
        if (e.refs.empty()) return r;
        const auto history = reachableLocked(b.head);
        for (const auto& ref : e.refs) if (history.count(ref)) return r; // already present
        break;
    }
    default:
        if (!e.refs.empty() && e.kind != EventKind::Merge) return r;
        break;
    }
    r.status = Status::Ok;
    return r;
}

void Store::applyLocked(Event& e) {
    if (e.kind == EventKind::Root || e.kind == EventKind::Fork) {
        Branch b;
        b.id = e.branch;
        b.conversation = e.conversation;
        if (e.kind == EventKind::Fork) {
            b.base = e.parents[0];
            b.parentBranch = events_.at(b.base).branch;
        }
        b.head = e.id;
        b.revision = 1;
        e.revision = 1;
        branches_[b.id] = b;
        conversations_.insert(e.conversation);
    } else {
        Branch& b = branches_.at(e.branch);
        e.revision = ++b.revision;
        b.head = e.id;
        if (e.kind == EventKind::Archive) b.archived = true;
        if (e.kind == EventKind::Restore) b.archived = false;
    }
    requests_[{e.author.value, e.requestId}] = e.id;
    order_.push_back(e.id);
    events_[e.id] = e;
}

Result Store::submit(Event e) {
    std::lock_guard lock(mutex_);
    Result r = validateLocked(e);
    if (r.status != Status::Ok) return r;
    if (failed_) { r.status = Status::IoError; return r; }
    if (file_) {
        const std::string rec = frame(encode(e));
        std::size_t toWrite = rec.size();
        bool injected = false;
        if (options_.testWriteLimit && fileSize_ + rec.size() > *options_.testWriteLimit) {
            toWrite = static_cast<std::size_t>(*options_.testWriteLimit > fileSize_ ? *options_.testWriteLimit - fileSize_ : 0);
            injected = true;
        }
        bool ok = std::fwrite(rec.data(), 1, toWrite, file_) == toWrite && std::fflush(file_) == 0 && !injected;
#ifdef EXODEX_POSIX
        if (ok && options_.fsync && ::fsync(fileno(file_)) != 0) ok = false;
#endif
        if (!ok) {
            // Never leave a partial record behind live data: cut back to the last
            // acknowledged record (best effort) and stop accepting writes.
            failed_ = true;
            std::fflush(file_);
#ifdef EXODEX_POSIX
            if (::ftruncate(fileno(file_), static_cast<off_t>(fileSize_)) != 0) { /* replay truncates a torn tail */ }
#endif
            r.status = Status::IoError;
            return r;
        }
        e.journalOffset = fileSize_;
        fileSize_ += rec.size();
    }
    applyLocked(e);
    r.revision = e.revision;
    return r;
}

bool Store::failed() const {
    std::lock_guard lock(mutex_);
    return failed_;
}

std::optional<Event> Store::event(const EventId& id) const {
    std::lock_guard lock(mutex_);
    if (auto it = events_.find(id); it != events_.end()) return it->second;
    return std::nullopt;
}

std::optional<Branch> Store::branch(const BranchId& id) const {
    std::lock_guard lock(mutex_);
    if (auto it = branches_.find(id); it != branches_.end()) return it->second;
    return std::nullopt;
}

std::vector<Branch> Store::branches(const ConversationId& c) const {
    std::lock_guard lock(mutex_);
    std::vector<Branch> out;
    for (const auto& id : order_) {
        const auto& e = events_.at(id);
        if (e.conversation == c && (e.kind == EventKind::Root || e.kind == EventKind::Fork))
            out.push_back(branches_.at(e.branch));
    }
    return out;
}

std::set<EventId> Store::reachableLocked(const EventId& head) const {
    std::set<EventId> out;
    std::deque<EventId> queue{head};
    while (!queue.empty()) {
        auto id = queue.front();
        queue.pop_front();
        if (!out.insert(id).second) continue;
        for (const auto& p : events_.at(id).parents) queue.push_back(p);
    }
    return out;
}

std::set<EventId> Store::reachable(const EventId& head) const {
    std::lock_guard lock(mutex_);
    if (!events_.count(head)) return {};
    return reachableLocked(head);
}

std::vector<ChatLine> Store::chat(const BranchId& id) const {
    std::lock_guard lock(mutex_);
    std::vector<ChatLine> out;
    auto bit = branches_.find(id);
    if (bit == branches_.end()) return out;
    std::set<EventId> reverted;
    for (EventId cur = bit->second.head;;) {
        const auto& e = events_.at(cur);
        if (e.kind == EventKind::Revert) reverted.insert(e.refs.begin(), e.refs.end());
        out.push_back({e.id, e.branch, e.kind, e.author, e.payload, false});
        if (e.parents.empty()) break;
        cur = e.parents[0];
    }
    std::reverse(out.begin(), out.end());
    for (auto& line : out) line.reverted = reverted.count(line.id) > 0;
    return out;
}

GraphProjection Store::graph(const ConversationId& c) const {
    std::lock_guard lock(mutex_);
    GraphProjection g;
    std::set<std::pair<EventId, EventId>> edges;
    for (const auto& id : order_) {
        const auto& e = events_.at(id);
        if (e.conversation != c || !significant(e.kind)) continue;
        g.nodes.push_back({e.id, e.branch, e.kind});
        for (EventId p : e.parents) {
            // Collapse message/claim chains to the nearest significant ancestor.
            while (!significant(events_.at(p).kind)) p = events_.at(p).parents.at(0);
            if (edges.insert({p, e.id}).second) g.edges.push_back({p, e.id});
        }
    }
    return g;
}

std::vector<EventId> Store::onlyIn(const BranchId& a, const BranchId& b) const {
    std::lock_guard lock(mutex_);
    std::vector<EventId> out;
    auto ia = branches_.find(a), ib = branches_.find(b);
    if (ia == branches_.end() || ib == branches_.end()) return out;
    const auto ra = reachableLocked(ia->second.head), rb = reachableLocked(ib->second.head);
    for (const auto& id : order_) if (ra.count(id) && !rb.count(id)) out.push_back(id);
    return out;
}

MergePreview Store::previewMerge(const BranchId& target, const EventId& expectedHead,
                                 const std::vector<EventId>& sources) const {
    std::lock_guard lock(mutex_);
    MergePreview m;
    m.targetHead = expectedHead;
    m.sources = sources;
    auto it = branches_.find(target);
    if (it == branches_.end()) { m.status = Status::UnknownBranch; return m; }
    if (it->second.head != expectedHead) { m.status = Status::StaleHead; return m; }
    if (sources.empty()) return m;
    const auto targetSet = reachableLocked(it->second.head);
    std::set<EventId> sourceSet;
    for (const auto& s : sources) {
        auto e = events_.find(s);
        if (e == events_.end()) { m.status = Status::UnknownParent; return m; }
        if (e->second.conversation != it->second.conversation || targetSet.count(s)) return m;
        const auto r = reachableLocked(s);
        sourceSet.insert(r.begin(), r.end());
    }
    auto revertedIn = [&](const std::set<EventId>& set) {
        std::set<EventId> rv;
        for (const auto& id : set) {
            const auto& e = events_.at(id);
            if (e.kind == EventKind::Revert) rv.insert(e.refs.begin(), e.refs.end());
        }
        return rv;
    };
    const auto targetReverted = revertedIn(targetSet);
    const auto sourceReverted = revertedIn(sourceSet);
    std::map<std::string, EventId> visible; // latest live claim per key on the target
    for (const auto& id : order_) {
        if (!targetSet.count(id) || targetReverted.count(id)) continue;
        const auto& e = events_.at(id);
        if (e.claim) visible[e.claim->key] = id;
    }
    for (const auto& id : order_) {
        if (!sourceSet.count(id) || targetSet.count(id)) continue;
        m.additions.push_back(id);
        const auto& e = events_.at(id);
        if (!e.claim || sourceReverted.count(id)) continue;
        if (!e.claim->verified) m.unverifiedClaims.push_back(id);
        if (auto v = visible.find(e.claim->key); v != visible.end()) {
            const auto& prev = events_.at(v->second);
            if (prev.claim->value != e.claim->value)
                m.conflicts.push_back({e.claim->key, prev.id, e.id, prev.claim->value, e.claim->value});
        } else {
            visible[e.claim->key] = id; // conflicts between sources are reported too
        }
    }
    m.status = Status::Ok;
    return m;
}

std::size_t Store::size() const {
    std::lock_guard lock(mutex_);
    return order_.size();
}

std::uint64_t Store::digest() const {
    std::lock_guard lock(mutex_);
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& id : order_) {
        const auto& e = events_.at(id);
        fnv(h, encode(e));
        fnv(h, std::to_string(e.revision));
    }
    for (const auto& [id, b] : branches_) {
        fnv(h, id.value);
        fnv(h, b.head.value);
        fnv(h, b.archived ? "a" : "l");
    }
    return h;
}

} // namespace exodex::dag
