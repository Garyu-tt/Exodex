//! Bounded, lossless extraction of relevant source lines with stable addresses.
//! Byte budget is deliberately not advertised as a token budget.
use super::*;
const SOURCE_MAX: usize = 4 * 1024 * 1024;
const LINE_MAX: usize = 100_000;
const BUDGET_MAX: usize = 128 * 1024;
const QUERY_MAX: usize = 512;

fn fingerprint(source: &str) -> String {
    let hash = source.bytes().fold(0xcbf29ce484222325u64, |h,b| (h ^ u64::from(b)).wrapping_mul(0x100000001b3));
    format!("{hash:016x}")
}
fn lines(source: &str) -> Result<Vec<&str>> {
    if source.len() > SOURCE_MAX { return Err("source exceeds 4 MiB".into()); }
    let lines: Vec<_> = source.lines().take(LINE_MAX+1).collect();
    if lines.len() > LINE_MAX { return Err("source exceeds line limit".into()); }
    Ok(lines)
}
pub(super) fn read_source(path: &str) -> Result<String> {
    let mut data = Vec::new();
    fs::File::open(path).map_err(|e| e.to_string())?.take((SOURCE_MAX+1) as u64)
        .read_to_end(&mut data).map_err(|e| e.to_string())?;
    if data.len() > SOURCE_MAX { return Err("source exceeds 4 MiB".into()); }
    String::from_utf8(data).map_err(|e| e.to_string())
}
fn header(source: &str, total: usize) -> String {
    format!("EXODEX-CONTEXT-1 source={} bytes={} lines={}\n", fingerprint(source), source.len(), total)
}
fn line_record(index: usize, content: &str) -> String {
    format!("L{}\t{}\n", index + 1, content)
}
fn pins(ranges: &str, count: usize) -> Result<Vec<usize>> {
    if ranges.len() > 2048 { return Err("pin list too long".into()); }
    let mut indices = vec![];
    if ranges == "-" { return Ok(indices); }
    for part in ranges.split(',') {
        let (a,b) = part.split_once('-').unwrap_or((part,part));
        let a: usize = a.parse().map_err(|_| "invalid pin start")?;
        let b: usize = b.parse().map_err(|_| "invalid pin end")?;
        if a == 0 || b < a || b > count || b-a >= 256 { return Err("invalid pin range".into()); }
        for i in a-1..b {
            if !indices.contains(&i) { indices.push(i); }
            if indices.len() > 256 { return Err("too many pinned lines".into()); }
        }
    }
    indices.sort_unstable();
    Ok(indices)
}
fn words(s: &str) -> impl Iterator<Item=&str> {
    s.split(|c: char| !c.is_alphanumeric() && c != '_').filter(|x| !x.is_empty())
}
fn score(line: &str, query: &[String]) -> usize {
    let tokens: Vec<_> = words(line).collect();
    query.iter().filter(|q| tokens.iter().any(|t| t.to_lowercase() == **q)).count()
}
pub(super) fn pack(source: &str, query: &str, pin_ranges: &str, budget: usize) -> Result<String> {
    if budget == 0 || budget > BUDGET_MAX || query.len() > QUERY_MAX { return Err("invalid byte budget/query size".into()); }
    let all = lines(source)?;
    let priority = pins(pin_ranges, all.len())?;
    let mut terms: Vec<_> = words(query).map(str::to_lowercase).collect();
    terms.sort_unstable();
    terms.dedup();
    if terms.is_empty() && priority.is_empty() { return Err("no search terms or mandatory ranges".into()); }
    let mut out = header(source, all.len());
    if out.len() > budget { return Err("budget smaller than header".into()); }
    let mut chosen = vec![false; all.len()];
    // Never truncate or silently omit mandatory facts.
    for i in priority {
        let line = line_record(i, all[i]);
        if out.len() + line.len() > budget { return Err("mandatory context exceeds byte budget".into()); }
        out.push_str(&line);
        chosen[i] = true;
    }
    let mut candidates: Vec<_> = all.iter().enumerate().filter_map(|(i,line)| {
        if chosen[i] { return None; }
        let s = score(line, &terms);
        (s > 0).then_some((std::cmp::Reverse(s), i))
    }).collect();
    candidates.sort_unstable();
    for (_,i) in candidates {
        let line = line_record(i, all[i]);
        if out.len() + line.len() <= budget { out.push_str(&line); chosen[i] = true; }
    }
    Ok(out)
}
pub(super) fn page(source: &str, id: &str, start: usize, end: usize, budget: usize) -> Result<String> {
    if id != fingerprint(source) { return Err("source changed: stale address".into()); }
    if budget == 0 || budget > BUDGET_MAX { return Err("invalid byte budget".into()); }
    let all = lines(source)?;
    if start == 0 || end < start || end > all.len() || end-start >= 256 { return Err("invalid page range".into()); }
    let mut out = header(source, all.len());
    for i in start-1..end {
        let r = line_record(i, all[i]);
        if out.len() + r.len() > budget { return Err("page exceeds byte budget; request a smaller range".into()); }
        out.push_str(&r);
    }
    Ok(out)
}
pub(super) fn bench() -> Result<String> {
    // Actual R006 engineering source, not generated filler. The gold anchors
    // were selected as the three independent statements controlling search cost.
    let source = include_str!("registry.rs");
    let required = [
        "if inspected >= s.budget",
        "let limit = ((s.budget - inspected) / 2).min(512)",
        "s.budget -= inspected",
    ];
    let all = lines(source)?;
    let mut hit = 0;
    let packed = pack(source, "budget inspected", "-", 2048)?;
    for phrase in required {
        let (i,line) = all.iter().enumerate().find(|(_,l)| l.contains(phrase)).ok_or("gold anchor missing")?;
        let r = line_record(i,line);
        if packed.lines().any(|l| l == r.trim_end_matches('\n')) { hit += 1; }
        let p = page(source, &fingerprint(source), i+1, i+1, 1024)?;
        if !p.contains(&r) { return Err("exact page failed".into()); }
    }
    if hit != required.len() { return Err(format!("context benchmark insufficient recall: {hit}/{}", required.len())); }
    Ok(format!("context_bench source_bytes={} packed_bytes={} gold_recall={hit}/{} byte_budget=2048 provider_calls=0", source.len(), packed.len(), required.len()))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn byte_budget_and_exact_pins() {
        let source = "αβ\nimportant budget\nvery long irrelevant line\n";
        let packed = pack(source, "budget", "1", 140).unwrap();
        assert!(packed.len() <= 140);
        assert!(packed.contains("L1\tαβ\n") && packed.contains("L2\timportant budget\n"));
        assert!(!packed.contains("irrelevant"));
        assert!(pack(source, "budget", "1", 20).is_err());
    }
    #[test] fn pin_overflow_fails() {
        let source = format!("{}\n", "a".repeat(512));
        assert!(pack(&source, "a", "1", 128).unwrap_err().contains("mandatory"));
    }
    #[test] fn stale_address_rejected() {
        let source = "a\nb\nc\n";
        let id = fingerprint(source);
        assert!(page(source, &id, 2, 2, 256).unwrap().contains("L2\tb\n"));
        assert!(page("a\nx\nc\n", &id, 2, 2, 256).unwrap_err().contains("stale"));
        assert!(page(source, &id, 0, 2, 256).is_err());
    }
    #[test] fn lexical_boundary_and_order() {
        let source = "notbudget\nbudget only\nbudget inspected\n";
        let packed = pack(source, "budget inspected", "-", 1000).unwrap();
        assert!(!packed.contains("notbudget"));
        assert!(packed.find("L3").unwrap() < packed.find("L2").unwrap());
    }
    #[test] fn actual_source_benchmark() {
        assert!(bench().unwrap().contains("gold_recall=3/3"));
    }
}

// Multi-source selection: an explicit manifest is the authority for addresses.
const MAX_DOCS: usize = 16;
const CORPUS_MAX: usize = 8 * 1024 * 1024;
const CORPUS_LINES: usize = 200_000;

struct Document<'a> { alias: &'a str, source: &'a str, pin_ranges: &'a str }
fn valid_alias(s: &str) -> bool {
    !s.is_empty() && s.len() <= 32 && s.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-' | b'.'))
}
fn bundle_record(alias: &str, i: usize, line: &str) -> String {
    format!("@{alias}:L{}\t{line}\n", i+1)
}
fn pack_bundle(docs: &[Document<'_>], query: &str, budget: usize) -> Result<String> {
    if docs.is_empty() || docs.len() > MAX_DOCS || query.len() > QUERY_MAX || budget == 0 || budget > BUDGET_MAX {
        return Err("invalid bundle size, query, or budget".into());
    }
    if docs.iter().map(|d| d.source.len()).sum::<usize>() > CORPUS_MAX { return Err("corpus byte limit".into()); }
    let mut terms: Vec<_> = words(query).map(str::to_lowercase).collect();
    terms.sort_unstable();
    terms.dedup();
    if terms.is_empty() && docs.iter().all(|d| d.pin_ranges == "-") { return Err("empty bundle query and pins".into()); }
    let mut all = vec![];
    let mut mandatory = vec![];
    let mut out = String::from("EXODEX-BUNDLE-1\n");
    let mut line_count = 0;
    for (di,d) in docs.iter().enumerate() {
        if !valid_alias(d.alias) || docs[..di].iter().any(|prior| prior.alias == d.alias) {
            return Err("invalid or duplicate source alias".into());
        }
        let ls = lines(d.source)?;
        line_count += ls.len();
        if line_count > CORPUS_LINES { return Err("corpus line limit".into()); }
        let p = pins(d.pin_ranges, ls.len())?;
        for i in p { mandatory.push((di,i)); }
        if mandatory.len() > 256 { return Err("too many bundle pins".into()); }
        out.push_str(&format!("source={}\tid={}\tbytes={}\tlines={}\n", d.alias, fingerprint(d.source), d.source.len(), ls.len()));
        all.push(ls);
    }
    if out.len() > budget { return Err("bundle headers exceed byte budget".into()); }
    let mut chosen: Vec<Vec<bool>> = all.iter().map(|ls| vec![false; ls.len()]).collect();
    for (di,i) in mandatory {
        let entry = bundle_record(docs[di].alias, i, all[di][i]);
        if out.len() + entry.len() > budget { return Err("mandatory bundle context exceeds budget".into()); }
        out.push_str(&entry);
        chosen[di][i] = true;
    }
    // Global rank by number of query terms, interleave files at equal score.
    // No duplicated content emitted for a pinned line.
    let mut ranked = vec![];
    for (di,ls) in all.iter().enumerate() {
        let mut local: Vec<_> = ls.iter().enumerate().filter_map(|(i,line)| {
            if chosen[di][i] { return None; }
            let s = score(line, &terms);
            (s > 0).then_some((std::cmp::Reverse(s), i))
        }).collect();
        local.sort_unstable();
        for (rank,(s,i)) in local.into_iter().enumerate() { ranked.push((s,rank,di,i)); }
    }
    ranked.sort_unstable();
    for (_,_,di,i) in ranked {
        let entry = bundle_record(docs[di].alias, i, all[di][i]);
        if out.len() + entry.len() <= budget { out.push_str(&entry); }
    }
    Ok(out)
}
struct ManifestEntry { alias: String, path: String, pins: String }
fn parse_manifest(text: &str) -> Result<Vec<ManifestEntry>> {
    let mut entries: Vec<ManifestEntry> = vec![];
    if text.len() > MAX_BYTES { return Err("manifest exceeds size limit".into()); }
    for line in text.lines().filter(|l| !l.is_empty() && !l.starts_with('#')) {
        let fields: Vec<_> = line.split('\t').collect();
        let [alias,path,pins] = fields.as_slice() else { return Err("manifest row must be ALIAS TAB PATH TAB PINS".into()); };
        if !valid_alias(alias) || path.is_empty() || path.len() > 1024 || entries.iter().any(|e| e.alias == *alias) {
            return Err("invalid manifest alias/path".into());
        }
        entries.push(ManifestEntry { alias: alias.to_string(), path: path.to_string(), pins: pins.to_string() });
        if entries.len() > MAX_DOCS { return Err("manifest source count exceeded".into()); }
    }
    if entries.is_empty() { return Err("manifest empty".into()); }
    Ok(entries)
}
pub(super) fn bundle_from_manifest(manifest: &str, query: &str, budget: usize) -> Result<String> {
    let entries = parse_manifest(&read_bounded(manifest)?)?;
    let mut source_bytes = 0;
    let mut sources = vec![];
    for e in &entries {
        let source = read_source(&e.path)?;
        source_bytes += source.len();
        if source_bytes > CORPUS_MAX { return Err("corpus byte limit".into()); }
        sources.push(source);
    }
    let docs: Vec<_> = entries.iter().zip(&sources).map(|(e,s)| Document { alias: &e.alias, source: s, pin_ranges: &e.pins }).collect();
    pack_bundle(&docs, query, budget)
}
pub(super) fn bundle_page(manifest: &str, alias: &str, id: &str, start: usize, end: usize, budget: usize) -> Result<String> {
    let entries = parse_manifest(&read_bounded(manifest)?)?;
    let entry = entries.iter().find(|e| e.alias == alias).ok_or("alias not in manifest")?;
    page(&read_source(&entry.path)?, id, start, end, budget)
}
pub(super) fn bundle_bench() -> Result<String> {
    let docs = [
        Document { alias: "registry", source: include_str!("registry.rs"), pin_ranges: "-" },
        Document { alias: "protocol", source: include_str!("protocol.rs"), pin_ranges: "-" },
        Document { alias: "runtime", source: include_str!("main.rs"), pin_ranges: "-" },
    ];
    let gold = [
        (0, "if inspected >= s.budget"),
        (0, "s.budget -= inspected"),
        (1, "proposal exceeds authorized depth"),
        (1, "proposal operation outside authorized scope"),
        (2, "declared task budgets exceed batch budget"),
    ];
    let budget = 4096;
    let query = "budget inspected proposal authorized depth scope batch";
    let result = pack_bundle(&docs, query, budget)?;
    let mut hit = 0;
    // Naive prefix baseline uses the SAME byte allowance and per-line
    // address format, with the same headers, before scoring any relevance.
    let mut baseline = String::from("EXODEX-BUNDLE-1\n");
    for d in &docs { baseline.push_str(&format!("source={}\tid={}\tbytes={}\tlines={}\n", d.alias, fingerprint(d.source), d.source.len(), lines(d.source)?.len())); }
    'outer: for d in &docs {
        for (i,l) in lines(d.source)?.iter().enumerate() {
            let r = bundle_record(d.alias,i,l);
            if baseline.len() + r.len() > budget { break 'outer; }
            baseline.push_str(&r);
        }
    }
    let mut baseline_hit = 0;
    for (di,needle) in gold {
        let d = &docs[di];
        let ls = lines(d.source)?;
        let (i,l) = ls.iter().enumerate().find(|(_,l)| l.contains(needle)).ok_or("benchmark anchor absent")?;
        let record = bundle_record(d.alias,i,l);
        if result.lines().any(|l| l == record.trim_end_matches('\n')) { hit += 1; }
        if baseline.lines().any(|l| l == record.trim_end_matches('\n')) { baseline_hit += 1; }
        // Independently recover each actual source line at its exact address.
        if !page(d.source, &fingerprint(d.source), i+1, i+1, 1024)?.contains(&line_record(i,l)) {
            return Err("bundle benchmark page recovery failed".into());
        }
    }
    if hit != gold.len() || result.len() > budget || hit <= baseline_hit { return Err(format!("bundle benchmark failed: ranked={hit}, prefix={baseline_hit}")); }
    Ok(format!("bundle_bench files={} corpus_bytes={} packed_bytes={} budget={} ranked_recall={hit}/{} prefix_recall={baseline_hit}/{} provider_calls=0", docs.len(), docs.iter().map(|d|d.source.len()).sum::<usize>(), result.len(), budget, gold.len(), gold.len()))
}

#[cfg(test)]
mod bundle_tests {
    use super::*;
    #[test] fn shared_budget_pins_and_aliases() {
        let docs = [Document {alias:"a",source:"pin alpha\nbudget foo\n",pin_ranges:"1"}, Document {alias:"b",source:"pin beta\nbudget bar\n",pin_ranges:"1"}];
        let packed = pack_bundle(&docs, "budget", 256).unwrap();
        assert!(packed.len() <= 256 && packed.contains("@a:L1\tpin alpha") && packed.contains("@b:L1\tpin beta"));
        assert!(pack_bundle(&docs, "budget", 30).is_err());
        let duplicate = [Document {alias:"a",source:"x",pin_ranges:"-"}, Document {alias:"a",source:"y",pin_ranges:"-"}];
        assert!(pack_bundle(&duplicate, "budget", 256).is_err());
    }
    #[test] fn manifest_rejects_ambiguous_alias() {
        assert!(parse_manifest("a\tfile1\t-\na\tfile2\t-").is_err());
        assert!(parse_manifest("../x\tfile1\t-").is_err());
        assert!(parse_manifest("a\tfile1\t-").is_ok());
    }
    #[test] fn ranked_real_corpus() { assert!(bundle_bench().unwrap().contains("ranked_recall=5/5")); }
}

#[path = "session.rs"]
mod session;
pub(super) use session::{session_bench, session_cli};
