//! Local, bounded, content-indexed ability registry. Trusted local directory only.
use super::*;
use std::{path::Path, sync::atomic::{AtomicU64, Ordering}};
const MAX_RECORD: usize = MAX_BYTES + 1024;
const MAX_ENTRIES: usize = 128;
static TEMP_SEQ: AtomicU64 = AtomicU64::new(0);

#[derive(Debug)]
struct Record { id: String, spec: String, ops: Vec<Op>, origin: String }
#[derive(Debug)]
pub(super) struct Receipt { pub id: String, pub reused: bool, pub searched: usize, pub inspected: usize, pub composed: usize, pub policy_traces: usize }

fn identifier(bytes: &[u8]) -> String {
    // Non-cryptographic index. Entire bytes are compared on collision.
    let hash = bytes.iter().fold(0xcbf29ce484222325_u64, |h, b| (h ^ u64::from(*b)).wrapping_mul(0x100000001b3));
    format!("{hash:016x}")
}
fn pack(spec: &str, ops: &[Op], origin: &str) -> String {
    let seq = if ops.is_empty() { "-".to_owned() } else { ops.iter().map(|o| o.name()).collect::<Vec<_>>().join(",") };
    format!("EXODEX-REGISTRY-1\n{origin}\n{seq}\n\n{spec}")
}
fn unpack(text: &str) -> Result<Record> {
    let (head, spec) = text.split_once("\n\n").ok_or("invalid record delimiter")?;
    let mut lines = head.split('\n');
    if lines.next() != Some("EXODEX-REGISTRY-1") { return Err("unknown registry version".into()); }
    let origin = lines.next().ok_or("missing origin")?;
    let parents: Vec<_> = origin.split('+').collect();
    if origin != "synthesized" && !(parents.len() <= 3 && parents.iter().all(|id| id.len() == 16 && id.bytes().all(|x| x.is_ascii_hexdigit()))) {
        return Err("invalid origin".into());
    }
    let ops_line = lines.next().ok_or("missing ops")?;
    if lines.next().is_some() { return Err("invalid record header".into()); }
    let ops = if ops_line == "-" { vec![] } else {
        ops_line.split(',').map(Op::parse).collect::<Result<Vec<_>>>()?
    };
    let s = parse_spec(spec)?;
    if !compatible(&ops, &s) || !matches(&ops, &s.train) || !matches(&ops, &s.holdout) {
        return Err("record qualification failed".into());
    }
    Ok(Record { id: identifier(text.as_bytes()), spec: spec.to_owned(), ops, origin: origin.to_owned() })
}
fn compatible(ops: &[Op], s: &Spec) -> bool {
    ops.len() <= s.depth && ops.iter().all(|op| s.ops.contains(op))
}
fn read_record(path: &Path) -> Result<String> {
    if !fs::symlink_metadata(path).map_err(|e| e.to_string())?.file_type().is_file() {
        return Err("record is not a regular file".into());
    }
    let mut bytes = Vec::new();
    fs::File::open(path).map_err(|e| e.to_string())?.take((MAX_RECORD + 1) as u64)
        .read_to_end(&mut bytes).map_err(|e| e.to_string())?;
    if bytes.len() > MAX_RECORD { return Err("record too large".into()); }
    String::from_utf8(bytes).map_err(|e| e.to_string())
}
fn load(path: &Path) -> Result<Record> {
    let r = unpack(&read_record(path)?)?;
    if path.file_name().and_then(|x| x.to_str()) != Some(format!("{}.ability", r.id).as_str()) {
        return Err("record identifier mismatch".into());
    }
    Ok(r)
}
fn all(dir: &Path) -> Result<Vec<Record>> {
    let mut records = vec![];
    // Bound directory traversal as well as the number of abilities.
    for (i, entry) in fs::read_dir(dir).map_err(|e| e.to_string())?.enumerate() {
        if i >= MAX_ENTRIES * 2 { return Err("registry directory limit".into()); }
        let path = entry.map_err(|e| e.to_string())?.path();
        if path.extension().and_then(|x| x.to_str()) != Some("ability") { continue; }
        if records.len() >= MAX_ENTRIES { return Err("registry capacity exceeded".into()); }
        records.push(load(&path)?);
    }
    records.sort_by(|a,b| (a.ops.len(), &a.id).cmp(&(b.ops.len(), &b.id)));
    Ok(records)
}
fn publish(dir: &Path, text: &str) -> Result<String> {
    let r = unpack(text)?;
    let target = dir.join(format!("{}.ability", r.id));
    let temp = dir.join(format!(".tmp-{}-{}", std::process::id(), TEMP_SEQ.fetch_add(1, Ordering::Relaxed)));
    let mut file = OpenOptions::new().write(true).create_new(true).open(&temp).map_err(|e| e.to_string())?;
    let result = (|| {
        file.write_all(text.as_bytes()).and_then(|_| file.sync_all()).map_err(|e| e.to_string())?;
        drop(file);
        match fs::hard_link(&temp, &target) {
            Ok(()) => Ok(r.id),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                if read_record(&target)? == text { Ok(r.id) } else { Err("index collision; record unchanged".into()) }
            }
            Err(e) => Err(e.to_string()),
        }
    })();
    let _ = fs::remove_file(&temp);
    result
}
// Search previously qualified abilities as macro instructions before primitives.
// Every attempted pair/triple is charged, including over-depth combinations.
fn compose(s: &Spec, records: &[Record], limit: usize, checked: &mut usize) -> Option<(Vec<Op>, String, usize)> {
    let choices: Vec<_> = records.iter().filter(|r| !r.ops.is_empty() && compatible(&r.ops, s)).collect();
    for length in [2, 3] {
        for a in &choices {
            for b in &choices {
                let third: Vec<Option<&&Record>> = if length == 2 { vec![None] } else { choices.iter().map(Some).collect() };
                for c in third {
                    if *checked >= limit { return None; }
                    *checked += 1;
                    let mut ops = a.ops.clone();
                    ops.extend_from_slice(&b.ops);
                    let mut origin = format!("{}+{}", a.id, b.id);
                    if let Some(c) = c { ops.extend_from_slice(&c.ops); origin.push('+'); origin.push_str(&c.id); }
                    if compatible(&ops, s) && matches(&ops, &s.train) { return Some((ops, origin, length)); }
                }
            }
        }
    }
    None
}
// Learn the primitive search ordering from distinct qualified programs.
// The original allowlist, depth and budget remain unchanged. No holdout
// examples from the current task enter this ranking.
fn learned_order(s: &mut Spec, records: &[Record]) -> usize {
    let mut unique: Vec<&[Op]> = vec![];
    for r in records {
        if !r.ops.is_empty() && !unique.contains(&r.ops.as_slice()) { unique.push(&r.ops); }
    }
    s.ops.sort_by_key(|op| std::cmp::Reverse(unique.iter().filter(|p| p.contains(op)).count()));
    unique.len()
}
pub(super) fn learn(spec: &str, dir: &Path) -> Result<Receipt> {
    learn_with_policy(spec, dir, false)
}
pub(super) fn learn_adaptive(spec: &str, dir: &Path) -> Result<Receipt> {
    learn_with_policy(spec, dir, true)
}
fn learn_with_policy(spec: &str, dir: &Path, adaptive: bool) -> Result<Receipt> {
    let mut s = parse_spec(spec)?;
    fs::create_dir_all(dir).map_err(|e| e.to_string())?;
    let records = all(dir)?;
    if let Some(r) = records.iter().find(|r| r.spec == spec) {
        return Ok(Receipt { id: r.id.clone(), reused: true, searched: 0, inspected: 0, composed: 0, policy_traces: 0 });
    }
    let mut inspected = 0;
    for r in &records {
        if !compatible(&r.ops, &s) { continue; }
        if inspected >= s.budget { return Err("registry candidate budget exhausted".into()); }
        inspected += 1;
        if matches(&r.ops, &s.train) {
            if !matches(&r.ops, &s.holdout) { return Err("reused candidate failed holdout; no fallback".into()); }
            if records.len() >= MAX_ENTRIES { return Err("registry full".into()); }
            let id = publish(dir, &pack(spec, &r.ops, &r.id))?;
            return Ok(Receipt { id, reused: true, searched: 0, inspected, composed: 0, policy_traces: 0 });
        }
    }
    if records.len() >= MAX_ENTRIES { return Err("registry full".into()); }
    // Reserve half the remaining budget for primitive synthesis, at most 512 macro attempts.
    let limit = ((s.budget - inspected) / 2).min(512);
    let mut checked = 0;
    let combined = compose(&s, &records, limit, &mut checked);
    inspected += checked;
    if let Some((ops, origin, composed)) = combined {
        if !matches(&ops, &s.holdout) { return Err("composition failed holdout; no fallback".into()); }
        let id = publish(dir, &pack(spec, &ops, &origin))?;
        return Ok(Receipt { id, reused: true, searched: 0, inspected, composed, policy_traces: 0 });
    }
    s.budget -= inspected;
    if s.budget == 0 { return Err("candidate budget exhausted".into()); }
    let policy_traces = if adaptive { learned_order(&mut s, &records) } else { 0 };
    let a = compile(&s)?;
    let id = publish(dir, &pack(spec, &a.ops, "synthesized"))?;
    Ok(Receipt { id, reused: false, searched: a.evaluated, inspected, composed: 0, policy_traces })
}
pub(super) fn recall(dir: &Path, id: &str, input: &str) -> Result<String> {
    if id.len() != 16 || !id.bytes().all(|x| x.is_ascii_hexdigit()) { return Err("invalid record id".into()); }
    if input.len() > MAX_BYTES { return Err("input too large".into()); }
    let r = load(&dir.join(format!("{id}.ability")))?;
    Ok(apply(&r.ops, input))
}
pub(super) fn describe(dir: &Path, id: &str) -> Result<String> {
    if id.len() != 16 || !id.bytes().all(|x| x.is_ascii_hexdigit()) { return Err("invalid record id".into()); }
    let r = load(&dir.join(format!("{id}.ability")))?;
    Ok(format!("id={} origin={} operations={}", r.id, r.origin, r.ops.iter().map(|o| o.name()).collect::<Vec<_>>().join(",")))
}

// Read-only typed object contract for the existing Frontear engine. All
// interpolated strings are constrained by the validated registry grammar.
pub(super) fn native_records(dir:&Path)->Result<Vec<(String,String,String)>>{
    Ok(all(dir)?.into_iter().map(|r|(r.id,r.ops.iter().map(|o|o.name()).collect::<Vec<_>>().join(","),r.origin)).collect())
}
pub(super) fn status(dir: &Path) -> Result<String> {
    let records = all(dir)?;
    let mut items = vec![format!(r#"{{"id":"registry-count","tag":"metrics","priority":1,"uses":0,"value":{}}}"#, records.len())];
    for r in &records {
        let ops = r.ops.iter().map(|o| o.name()).collect::<Vec<_>>().join(",");
        items.push(format!(r#"{{"id":"ability-{}","tag":"abilities","priority":0.7,"uses":0,"value":"{}","origin":"{}"}}"#, r.id, ops, r.origin));
    }
    Ok(format!(r#"{{"schema":"EXODEX-FRONTEAR-1","items":[{}]}}"#, items.join(",")))
}

#[cfg(test)]
mod tests {
    use super::*;
    const DEMO: &str = include_str!("../examples/log-key.tsv");
    const NEXT: &str = "op\ttrim\nop\tlower\nop\tcollapse\nop\tstrip-error\nop\tdash\ntrain\t ERROR:  Out   Of Memory \tout-of-memory\nholdout\t ERROR:  New   Problem \tnew-problem\nbudget\t1\n";
    struct Scratch(std::path::PathBuf);
    impl Scratch {
        fn new() -> Self {
            let p = env::temp_dir().join(format!("exodex-registry-test-{}-{}", std::process::id(), TEMP_SEQ.fetch_add(1, Ordering::Relaxed)));
            fs::create_dir(&p).unwrap();
            Self(p)
        }
    }
    impl Drop for Scratch { fn drop(&mut self) { let _ = fs::remove_dir_all(&self.0); } }
    #[test] fn learns_and_transfers_with_no_search() {
        let d = Scratch::new();
        let first = learn(DEMO, &d.0).unwrap();
        assert_eq!(first.searched, 8628);
        let exact = learn(DEMO, &d.0).unwrap();
        assert_eq!(exact.id, first.id);
        assert_eq!(exact.searched, 0);
        let next = learn(NEXT, &d.0).unwrap();
        assert!(next.reused);
        assert_eq!((next.searched, next.inspected), (0, 1));
        assert_ne!(next.id, first.id);
        assert!(describe(&d.0, &next.id).unwrap().contains(&format!("origin={}", first.id)));
        assert_eq!(recall(&d.0, &next.id, " ERROR:  New   Problem ").unwrap(), "new-problem");
    }
    #[test] fn corrupt_record_fails_closed() {
        let d = Scratch::new();
        let first = learn(DEMO, &d.0).unwrap();
        fs::write(d.0.join(format!("{}.ability", first.id)), "invalid").unwrap();
        assert!(learn(NEXT, &d.0).is_err());
        assert!(recall(&d.0, &first.id, "test").is_err());
    }
    #[test] fn holdout_failure_does_not_publish() {
        let d = Scratch::new();
        learn(DEMO, &d.0).unwrap();
        let bad = NEXT.replace("new-problem", "wrong");
        assert!(learn(&bad, &d.0).unwrap_err().contains("holdout"));
        assert_eq!(all(&d.0).unwrap().len(), 1);
    }
    #[test] fn combines_two_previously_learned_abilities() {
        let d = Scratch::new();
        let a = learn("op\tlower\ntrain\tALPHA\talpha\nholdout\tBETA\tbeta", &d.0).unwrap();
        let b = learn("op\tdash\ntrain\ta b\ta-b\nholdout\tc d\tc-d", &d.0).unwrap();
        let t = learn("op\tlower\nop\tdash\ntrain\tONE TWO\tone-two\nholdout\tTHREE FOUR\tthree-four\nbudget\t16", &d.0).unwrap();
        assert_eq!((t.searched, t.composed), (0, 2));
        assert!(t.inspected <= 16);
        let desc = describe(&d.0, &t.id).unwrap();
        assert!(desc.contains(&a.id) && desc.contains(&b.id));
        assert_eq!(recall(&d.0, &t.id, "HELLO WORLD").unwrap(), "hello-world");
    }
    #[test] fn identity_roundtrip() {
        let d = Scratch::new();
        let r = learn("op\tlower\ntrain\t123\t123\nholdout\t456\t456", &d.0).unwrap();
        assert_eq!(recall(&d.0, &r.id, "ABC").unwrap(), "ABC");
    }
    #[test] fn wrong_filename_rejected() {
        let d = Scratch::new();
        let first = learn(DEMO, &d.0).unwrap();
        fs::rename(d.0.join(format!("{}.ability", first.id)), d.0.join("0000000000000000.ability")).unwrap();
        assert!(all(&d.0).is_err());
    }
}

