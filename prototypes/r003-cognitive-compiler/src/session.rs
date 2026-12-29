//! A bounded, append-only context delivery session. No provider or cache API.
use super::*;
use std::io::BufRead;

const REQUEST_MAX: usize = 64;
const REQUEST_BYTES: u64 = 1024;
const DELTA: &str = "EXODEX-DELTA-1\n";
const END: &str = "END\n";

struct Snapshot {
    entry: ManifestEntry,
    source: String,
    id: String,
    seen: Vec<bool>,
}
struct Session {
    docs: Vec<Snapshot>,
    remaining: usize,
    requests: usize,
}

impl Session {
    fn open(
        entries: Vec<ManifestEntry>, budget: usize,
        mut read: impl FnMut(&str) -> Result<String>,
    ) -> Result<(Self, String)> {
        if budget == 0 || budget > BUDGET_MAX || entries.is_empty() || entries.len() > MAX_DOCS {
            return Err("invalid session size/budget".into());
        }
        let mut session = Self { docs: vec![], remaining: budget, requests: 0 };
        let mut bytes = 0;
        let mut count = 0;
        let mut mandatory = vec![];
        let mut out = format!("EXODEX-SESSION-1 budget={budget}\n");
        for entry in entries {
            let source = read(&entry.path)?;
            bytes += source.len();
            if bytes > CORPUS_MAX { return Err("corpus byte limit".into()); }
            let ls = lines(&source)?;
            count += ls.len();
            if count > CORPUS_LINES { return Err("corpus line limit".into()); }
            for i in pins(&entry.pins, ls.len())? { mandatory.push((session.docs.len(), i)); }
            if mandatory.len() > 256 { return Err("too many session pins".into()); }
            let id = fingerprint(&source);
            out.push_str(&format!("source={}\tid={id}\tbytes={}\tlines={}\n", entry.alias, source.len(), ls.len()));
            let seen = vec![false; ls.len()];
            session.docs.push(Snapshot { entry, source, id, seen });
        }
        // Opening is transactional, including all mandatory records and framing.
        let all = session.docs.iter().map(|d| lines(&d.source)).collect::<Result<Vec<_>>>()?;
        for &(di,i) in &mandatory {
            let d = &session.docs[di];
            out.push_str(&bundle_record(&d.entry.alias, i, all[di][i]));
            if out.len() + END.len() > budget { return Err("mandatory session context exceeds budget".into()); }
        }
        out.push_str(END);
        session.commit(&mandatory, &out)?;
        Ok((session, out))
    }

    fn commit(&mut self, chosen: &[(usize, usize)], out: &str) -> Result<()> {
        if out.len() > self.remaining { return Err("session byte budget exhausted".into()); }
        self.remaining -= out.len();
        for &(di,i) in chosen { self.docs[di].seen[i] = true; }
        Ok(())
    }

    fn verify(&self, mut read: impl FnMut(&str) -> Result<String>) -> Result<()> {
        // Compare complete bytes, not just the public noncryptographic address.
        // All manifest sources must still agree with the original snapshot.
        for d in &self.docs {
            if read(&d.entry.path)? != d.source { return Err(format!("source changed: stale session ({})", d.entry.alias)); }
        }
        Ok(())
    }

    fn request(&mut self, input: &str, read: impl FnMut(&str) -> Result<String>) -> Result<String> {
        if self.requests >= REQUEST_MAX { return Err("session request limit".into()); }
        self.requests += 1;
        if input.len() as u64 > REQUEST_BYTES { return Err("session request too long".into()); }
        self.verify(read)?;
        let fields: Vec<_> = input.split('\t').collect();
        match fields.as_slice() {
            ["page", alias, id, a, b] => {
                let a = a.parse().map_err(|_| "invalid page start")?;
                let b = b.parse().map_err(|_| "invalid page end")?;
                self.page(alias, id, a, b)
            }
            ["find", limit, query] => {
                let limit = limit.parse().map_err(|_| "invalid find byte limit")?;
                self.find(query, limit)
            }
            _ => Err("request must be page TAB ALIAS TAB ID TAB START TAB END or find TAB BYTES TAB QUERY".into()),
        }
    }

    fn page(&mut self, alias: &str, id: &str, start: usize, end: usize) -> Result<String> {
        let di = self.docs.iter().position(|d| d.entry.alias == alias).ok_or("alias not in session")?;
        let d = &self.docs[di];
        if d.id != id { return Err("source changed: stale address".into()); }
        let ls = lines(&d.source)?;
        if start == 0 || end < start || end > ls.len() || end-start >= 256 { return Err("invalid page range".into()); }
        let mut out = String::from(DELTA);
        let mut chosen = vec![];
        for i in start-1..end {
            if d.seen[i] { continue; }
            let record = bundle_record(alias, i, ls[i]);
            if out.len() + record.len() + END.len() > self.remaining {
                return Err("page exceeds remaining session budget; request a smaller range".into());
            }
            out.push_str(&record);
            chosen.push((di,i));
        }
        out.push_str(END);
        self.commit(&chosen, &out)?;
        Ok(out)
    }

    fn find(&mut self, query: &str, limit: usize) -> Result<String> {
        if query.len() > QUERY_MAX || limit == 0 || limit > BUDGET_MAX { return Err("invalid find query/budget".into()); }
        let mut terms: Vec<_> = words(query).map(str::to_lowercase).collect();
        terms.sort_unstable();
        terms.dedup();
        if terms.is_empty() { return Err("empty find query".into()); }
        let cap = limit.min(self.remaining);
        if cap < DELTA.len() + END.len() { return Err("find response header exceeds budget".into()); }
        let all = self.docs.iter().map(|d| lines(&d.source)).collect::<Result<Vec<_>>>()?;
        let mut ranked = vec![];
        for (di, ls) in all.iter().enumerate() {
            let mut local: Vec<_> = ls.iter().enumerate().filter_map(|(i,line)| {
                if self.docs[di].seen[i] { return None; }
                let s = score(line, &terms);
                (s > 0).then_some((std::cmp::Reverse(s), i))
            }).collect();
            local.sort_unstable();
            for (rank, (s,i)) in local.into_iter().enumerate() { ranked.push((s,rank,di,i)); }
        }
        ranked.sort_unstable();
        let mut out = String::from(DELTA);
        let mut chosen = vec![];
        for (_,_,di,i) in ranked {
            let record = bundle_record(&self.docs[di].entry.alias, i, all[di][i]);
            if out.len() + record.len() + END.len() <= cap {
                out.push_str(&record);
                chosen.push((di,i));
            }
        }
        out.push_str(END);
        self.commit(&chosen, &out)?;
        Ok(out)
    }
}

// The input is bounded before allocation: a line without a newline cannot
// cause an unbounded stdin read. EOF closes the in-memory session.
fn serve(mut session: Session, opening: &str, mut input: impl BufRead,
    mut output: impl std::io::Write, mut read: impl FnMut(&str) -> Result<String>) -> Result<()> {
    let mut send = |s: &str| output.write_all(s.as_bytes()).and_then(|_| output.flush()).map_err(|e| e.to_string());
    send(opening)?;
    loop {
        let mut raw = Vec::new();
        let n = (&mut input).take(REQUEST_BYTES + 1).read_until(b'\n', &mut raw).map_err(|e| e.to_string())?;
        if n == 0 { return Ok(()); }
        if n as u64 > REQUEST_BYTES { return Err("session request too long".into()); }
        let input = std::str::from_utf8(&raw).map_err(|_| "invalid UTF-8 request")?;
        let input = input.strip_suffix('\n').unwrap_or(input);
        let input = input.strip_suffix('\r').unwrap_or(input);
        send(&session.request(input, &mut read)?)?;
    }
}

pub(crate) fn session_cli(manifest: &str, budget: usize) -> Result<()> {
    let entries = parse_manifest(&read_bounded(manifest)?)?;
    let (session, opening) = Session::open(entries, budget, read_source)?;
    serve(session, &opening, std::io::stdin().lock(), std::io::stdout().lock(), read_source)
}

fn fixture_entries(sources: &[(&str,&str)]) -> Vec<ManifestEntry> {
    sources.iter().map(|(alias,_)| ManifestEntry { alias: alias.to_string(), path: alias.to_string(), pins: "-".into() }).collect()
}
fn fixture_read(sources: &[(&str,&str)], path: &str) -> Result<String> {
    sources.iter().find(|(a,_)| *a == path).map(|(_,s)| s.to_string()).ok_or_else(|| "fixture source missing".into())
}
fn fixture_open(sources: &[(&str,&str)], budget: usize) -> Result<(Session,String)> {
    Session::open(fixture_entries(sources), budget, |p| fixture_read(sources,p))
}

// Same real source windows, same addressing and framing, same snapshot
// preamble; only the repeated-read baseline emits previously delivered lines.
pub(crate) fn session_bench() -> Result<String> {
    let sources = [
        ("registry", include_str!("registry.rs")),
        ("protocol", include_str!("protocol.rs")),
        ("runtime", include_str!("main.rs")),
    ];
    let anchors = ["if inspected >= s.budget", "proposal exceeds authorized depth", "declared task budgets exceed batch budget"];
    let budget = 8192;
    let (mut session, opening) = fixture_open(&sources, budget)?;
    let mut baseline_bytes = opening.len();
    let mut session_bytes = opening.len();
    let mut requested = 0;
    let mut records = std::collections::BTreeSet::new();
    let mut expected = std::collections::BTreeSet::new();
    for ((alias,source),anchor) in sources.iter().zip(anchors) {
        let ls = lines(source)?;
        let focal = ls.iter().position(|l| l.contains(anchor)).ok_or("session benchmark anchor missing")? + 1;
        let start = focal.checked_sub(4).ok_or("benchmark anchor too early")?;
        let end = start + 11;
        if end+4 > ls.len() { return Err("benchmark window outside source".into()); }
        let id = fingerprint(source);
        for (a,b) in [(start,end),(start+4,end+4),(start,end)] {
            let command = format!("page\t{alias}\t{id}\t{a}\t{b}");
            let delta = session.request(&command, |p| fixture_read(&sources,p))?;
            session_bytes += delta.len();
            baseline_bytes += DELTA.len() + END.len();
            for i in a-1..b {
                let r = bundle_record(alias,i,ls[i]);
                baseline_bytes += r.len();
                expected.insert(r.trim_end_matches('\n').to_string());
                requested += 1;
            }
            for record in delta.lines().filter(|l| l.starts_with('@')) {
                if !records.insert(record.to_string()) { return Err("duplicate session record".into()); }
            }
        }
    }
    if records != expected || session_bytes != budget-session.remaining || session_bytes >= baseline_bytes || session_bytes > budget {
        return Err("session benchmark mismatch".into());
    }
    Ok(format!("session_bench files=3 requests=9 requested_lines={requested} unique_lines={} session_bytes={session_bytes} reread_bytes={baseline_bytes} budget={budget} duplicate_lines={} coverage={}/{} provider_calls=0",
        records.len(), requested-records.len(), records.len(), expected.len()))
}

#[cfg(test)]
mod tests {
    use super::*;
    const SOURCES: &[(&str,&str)] = &[("a","α budget\nbeta budget\nthird\nfourth\n"),("b","other budget\n")];
    #[test]
    fn overlap_replay_and_exact_bytes() {
        let (mut s, opening) = fixture_open(SOURCES, 1024).unwrap();
        let id = fingerprint(SOURCES[0].1);
        let get = |s: &mut Session,a,b| s.request(&format!("page\ta\t{id}\t{a}\t{b}"), |p| fixture_read(SOURCES,p)).unwrap();
        let first = get(&mut s,1,2);
        let next = get(&mut s,2,3);
        let replay = get(&mut s,1,3);
        assert!(first.contains("@a:L1\tα budget\n") && first.contains("@a:L2\tbeta budget\n"));
        assert_eq!(next, format!("{DELTA}@a:L3\tthird\n{END}"));
        assert_eq!(replay, format!("{DELTA}{END}"));
        assert_eq!(1024-s.remaining, opening.len()+first.len()+next.len()+replay.len());
    }
    #[test]
    fn failed_page_is_atomic_and_budget_shared() {
        // Use the exact same decimal width in the opening budget field.
        let (_,opening) = fixture_open(SOURCES, 256).unwrap();
        let exact = opening.len()+DELTA.len()+END.len()+bundle_record("a",0,"α budget").len();
        let (mut s,actual_opening) = fixture_open(SOURCES, exact).unwrap();
        assert_eq!(opening.len(), actual_opening.len());
        let id = fingerprint(SOURCES[0].1);
        assert!(s.request(&format!("page\ta\t{id}\t1\t2"), |p| fixture_read(SOURCES,p)).is_err());
        assert_eq!(s.remaining, exact-opening.len());
        assert!(!s.docs[0].seen[0]);
        assert!(s.request(&format!("page\ta\t{id}\t1\t1"), |p| fixture_read(SOURCES,p)).is_ok());
        assert_eq!(s.remaining, 0);
        assert!(s.request("find\t100\tbudget", |p| fixture_read(SOURCES,p)).is_err());
    }
    #[test]
    fn stale_sources_even_on_replay_and_other_alias() {
        let (mut s,_) = fixture_open(SOURCES, 1024).unwrap();
        let cmd = format!("page\ta\t{}\t1\t1",fingerprint(SOURCES[0].1));
        s.request(&cmd, |p| fixture_read(SOURCES,p)).unwrap();
        let left = s.remaining;
        assert!(s.request(&cmd, |p| if p=="b" { Ok("changed budget\n".into()) } else { fixture_read(SOURCES,p) }).unwrap_err().contains("stale session"));
        assert_eq!(s.remaining,left);
        assert!(s.request("page\ta\tbad\t1\t1", |p| fixture_read(SOURCES,p)).unwrap_err().contains("stale address"));
    }
    #[test]
    fn pins_find_and_pages_share_deduplication() {
        let mut entries = fixture_entries(SOURCES);
        entries[0].pins = "1".into();
        let (mut s,opening) = Session::open(entries,1024,|p| fixture_read(SOURCES,p)).unwrap();
        assert!(opening.contains("@a:L1\tα budget\n"));
        let d = s.request("find\t512\tbudget",|p| fixture_read(SOURCES,p)).unwrap();
        assert!(!d.contains("@a:L1") && d.contains("@a:L2") && d.contains("@b:L1"));
        assert_eq!(s.request("find\t512\tbudget",|p| fixture_read(SOURCES,p)).unwrap(),format!("{DELTA}{END}"));
        let p = s.request(&format!("page\ta\t{}\t1\t4",fingerprint(SOURCES[0].1)),|p| fixture_read(SOURCES,p)).unwrap();
        assert!(p.contains("@a:L3") && p.contains("@a:L4") && !p.contains("@a:L2"));
    }
    #[test]
    fn bounded_stream_and_flushable_protocol() {
        let (s,opening) = fixture_open(SOURCES,1024).unwrap();
        let mut out = vec![];
        serve(s,&opening,&b"find\t512\tbudget\nfind\t512\tbudget\n"[..],&mut out,|p| fixture_read(SOURCES,p)).unwrap();
        let out = String::from_utf8(out).unwrap();
        assert_eq!(out.matches("@a:L1\t").count(),1);
        assert!(out.ends_with(&format!("{DELTA}{END}")));
        let (s,opening) = fixture_open(SOURCES,1024).unwrap();
        let large = vec![b'x'; REQUEST_BYTES as usize+1];
        let mut out = vec![];
        assert!(serve(s,&opening,&large[..],&mut out,|p| fixture_read(SOURCES,p)).unwrap_err().contains("too long"));
        assert_eq!(out,opening.as_bytes());
    }
    #[test]
    fn request_limit() {
        let (mut s,_) = fixture_open(SOURCES,8192).unwrap();
        for _ in 0..REQUEST_MAX { s.request("find\t64\tabsent",|p| fixture_read(SOURCES,p)).unwrap(); }
        assert!(s.request("find\t64\tabsent",|p| fixture_read(SOURCES,p)).unwrap_err().contains("request limit"));
    }
    #[test]
    fn benchmark_real_overlapping_windows() {
        let result = session_bench().unwrap();
        assert!(result.contains("requested_lines=108 unique_lines=48") && result.contains("coverage=48/48"));
    }
}
