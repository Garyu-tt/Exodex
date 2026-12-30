use std::{env, fs::{self, OpenOptions}, io::{Read, Write}, process::ExitCode};

mod registry;
mod protocol;
mod benchmark;
mod context;
mod autopilot;
mod disk;
mod plugins;
mod provider;
mod viewer;

type Result<T> = std::result::Result<T, String>;
const MAX_BYTES: usize = 65_536;
const MAX_BUDGET: usize = 20_000;
const MAX_DEPTH: usize = 8;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Op { Trim, Lower, Upper, Collapse, Dash, Underscore, StripError, StripWarn, StripInfo }
impl Op {
    fn parse(s: &str) -> Result<Self> {
        match s {
            "trim" => Ok(Self::Trim), "lower" => Ok(Self::Lower), "upper" => Ok(Self::Upper),
            "collapse" => Ok(Self::Collapse), "dash" => Ok(Self::Dash),
            "underscore" => Ok(Self::Underscore), "strip-error" => Ok(Self::StripError),
            "strip-warn" => Ok(Self::StripWarn), "strip-info" => Ok(Self::StripInfo),
            _ => Err(format!("unknown operation: {s}")),
        }
    }
    fn name(self) -> &'static str {
        match self {
            Self::Trim => "trim", Self::Lower => "lower", Self::Upper => "upper",
            Self::Collapse => "collapse", Self::Dash => "dash", Self::Underscore => "underscore",
            Self::StripError => "strip-error", Self::StripWarn => "strip-warn", Self::StripInfo => "strip-info",
        }
    }
    fn apply(self, s: &str) -> String {
        match self {
            Self::Trim => s.trim().to_owned(),
            Self::Lower => s.to_ascii_lowercase(),
            Self::Upper => s.to_ascii_uppercase(),
            Self::Collapse => s.split_whitespace().collect::<Vec<_>>().join(" "),
            Self::Dash => s.replace(' ', "-"),
            Self::Underscore => s.replace(' ', "_"),
            Self::StripError => s.strip_prefix("error:").unwrap_or(s).to_owned(),
            Self::StripWarn => s.strip_prefix("warn:").unwrap_or(s).to_owned(),
            Self::StripInfo => s.strip_prefix("info:").unwrap_or(s).to_owned(),
        }
    }
}
type Example = (String, String);
#[derive(Debug)]
struct Spec { ops: Vec<Op>, train: Vec<Example>, holdout: Vec<Example>, depth: usize, budget: usize }

fn parse_spec(text: &str) -> Result<Spec> {
    if text.len() > MAX_BYTES { return Err("spec too large".into()); }
    let mut s = Spec { ops: vec![], train: vec![], holdout: vec![], depth: 5, budget: 10_000 };
    let mut depth_seen = false;
    let mut budget_seen = false;
    for line in text.lines() {
        if line.is_empty() || line.starts_with('#') { continue; }
        let fields: Vec<_> = line.split('\t').collect();
        match fields.as_slice() {
            ["op", name] => {
                let op = Op::parse(name)?;
                if s.ops.contains(&op) { return Err("duplicate operation".into()); }
                s.ops.push(op);
            }
            ["depth", n] if !depth_seen => { s.depth = n.parse().map_err(|_| "invalid depth")?; depth_seen = true; }
            ["budget", n] if !budget_seen => { s.budget = n.parse().map_err(|_| "invalid budget")?; budget_seen = true; }
            [kind @ ("train" | "holdout"), input, expected] => {
                if input.len() > 512 || expected.len() > 512 { return Err("example exceeds 512 bytes".into()); }
                let pair = (input.to_string(), expected.to_string());
                if *kind == "train" { s.train.push(pair); } else { s.holdout.push(pair); }
            }
            _ => return Err(format!("invalid spec line: {line}")),
        }
    }
    if s.ops.is_empty() || s.train.is_empty() || s.holdout.is_empty() ||
        s.depth > MAX_DEPTH || s.budget == 0 || s.budget > MAX_BUDGET ||
        s.train.len() > 32 || s.holdout.len() > 32 {
        return Err("missing examples/operations or invalid depth/budget/example count".into());
    }
    if s.holdout.iter().any(|(x, _)| s.train.iter().any(|(y, _)| x == y)) {
        return Err("holdout overlaps training inputs".into());
    }
    Ok(s)
}
fn apply(ops: &[Op], input: &str) -> String {
    ops.iter().fold(input.to_owned(), |value, op| op.apply(&value))
}
fn matches(ops: &[Op], examples: &[Example]) -> bool {
    examples.iter().all(|(input, expected)| apply(ops, input) == *expected)
}
#[derive(Debug, PartialEq, Eq)]
struct Ability { ops: Vec<Op>, evaluated: usize }

fn search_at_depth(s: &Spec, depth: usize, prefix: &mut Vec<Op>, count: &mut usize) -> Result<Option<Vec<Op>>> {
    if depth == 0 {
        if *count >= s.budget { return Err("candidate budget exhausted; no ability published".into()); }
        *count += 1;
        return Ok(matches(prefix, &s.train).then(|| prefix.clone()));
    }
    for &op in &s.ops {
        prefix.push(op);
        let result = search_at_depth(s, depth - 1, prefix, count);
        prefix.pop();
        if let Some(found) = result? { return Ok(Some(found)); }
    }
    Ok(None)
}
fn compile(s: &Spec) -> Result<Ability> {
    let mut count = 0;
    for depth in 0..=s.depth {
        if let Some(ops) = search_at_depth(s, depth, &mut vec![], &mut count)? {
            // Holdout is a gate, never a search oracle. No fallback after failure.
            if !matches(&ops, &s.holdout) { return Err("holdout rejected selected candidate; no ability published".into()); }
            return Ok(Ability { ops, evaluated: count });
        }
    }
    Err("search space exhausted; no ability published".into())
}
fn encode(ops: &[Op]) -> String {
    let mut out = String::from("EXODEX-ABILITY-1\n");
    for op in ops { out.push_str(op.name()); out.push('\n'); }
    out
}
fn decode(text: &str) -> Result<Vec<Op>> {
    let mut lines = text.lines();
    if lines.next() != Some("EXODEX-ABILITY-1") { return Err("invalid ability version".into()); }
    let ops: Vec<Op> = lines.map(Op::parse).collect::<Result<_>>()?;
    if ops.len() > MAX_DEPTH { return Err("ability exceeds depth limit".into()); }
    Ok(ops)
}
fn read_bounded(path: &str) -> Result<String> {
    let file = fs::File::open(path).map_err(|e| e.to_string())?;
    let mut data = Vec::new();
    file.take((MAX_BYTES + 1) as u64).read_to_end(&mut data).map_err(|e| e.to_string())?;
    if data.len() > MAX_BYTES { return Err("file too large".into()); }
    String::from_utf8(data).map_err(|e| e.to_string())
}
fn parse_batch(text: &str, total: usize) -> Result<Vec<&str>> {
    if total == 0 || total > MAX_BUDGET { return Err("invalid batch budget".into()); }
    let specs: Vec<_> = text.split("\n%%\n").collect();
    if specs.len() > 16 { return Err("batch exceeds 16 tasks".into()); }
    let declared = specs.iter().try_fold(0usize, |sum, spec| parse_spec(spec).map(|s| sum + s.budget))?;
    if declared > total { return Err("declared task budgets exceed batch budget".into()); }
    Ok(specs)
}
fn native_input()->Result<String>{
    let mut bytes=vec![];
    std::io::stdin().take((MAX_BYTES+1) as u64).read_to_end(&mut bytes).map_err(|e|e.to_string())?;
    if bytes.len()>MAX_BYTES{return Err("native input exceeds byte budget".into())}
    String::from_utf8(bytes).map_err(|_|"native input is not UTF-8".into())
}
fn run(args: &[String]) -> Result<()> {
    match args {
        [] => Err("Launch the native Exodex host, or use an explicit CLI command. disk-serve is a legacy diagnostic.".into()),
        [cmd, root] if cmd == "disk-module-status" => {
            print!("{}",plugins::wire(std::path::Path::new(root))?);Ok(())
        }
        [cmd, root] if cmd == "disk-module-install" => {
            println!("{}",plugins::install(std::path::Path::new(root),&native_input()?)?);Ok(())
        }
        [cmd, root] if cmd == "disk-native-state" => {
            print!("{}",disk::native_state(std::path::Path::new(root))?);Ok(())
        }
        [cmd, root] if cmd == "disk-native-message" => {
            println!("{}",disk::message(std::path::Path::new(root),&native_input()?)?);Ok(())
        }
        [cmd, root] if cmd == "disk-native-command" => {
            println!("{}",disk::enqueue(std::path::Path::new(root),&native_input()?)?);Ok(())
        }
        [cmd, root] if cmd == "disk-native-provider" => {
            disk::configure_provider(std::path::Path::new(root),&native_input()?)
        }
        [cmd, root] if cmd == "disk-serve" => viewer::serve(std::path::PathBuf::from(root),false),
        [cmd, root] if cmd == "disk-init" => disk::init(std::path::Path::new(root)),
        [cmd, root, model] if cmd == "disk-provider" => disk::configure_provider(std::path::Path::new(root),model),
        [cmd, root] if cmd == "disk-status" => {
            println!("{}",disk::state(std::path::Path::new(root))?);Ok(())
        }
        [cmd, root, file] if cmd == "disk-message" => {
            println!("{}",disk::message(std::path::Path::new(root),&read_bounded(file)?)?);Ok(())
        }
        [cmd, root, file] if cmd == "disk-command" => {
            println!("{}",disk::enqueue(std::path::Path::new(root),&read_bounded(file)?)?);Ok(())
        }
        [cmd, root] if cmd == "disk-pump" => {
            println!("processed={}",disk::pump(std::path::Path::new(root))?);Ok(())
        }
        [cmd, spec, output] if cmd == "compile" => {
            let s = parse_spec(&read_bounded(spec)?)?;
            let ability = compile(&s)?;
            let mut file = OpenOptions::new().write(true).create_new(true).open(output).map_err(|e| e.to_string())?;
            file.write_all(encode(&ability.ops).as_bytes()).and_then(|_| file.sync_all()).map_err(|e| e.to_string())?;
            println!("qualified: candidates={} train={} holdout={} operations={} provider_calls=0",
                ability.evaluated, s.train.len(), s.holdout.len(), ability.ops.len());
            Ok(())
        }
        [cmd, ability, input] if cmd == "apply" => {
            if input.len() > MAX_BYTES { return Err("input too large".into()); }
            let ops = decode(&read_bounded(ability)?)?;
            println!("{}", apply(&ops, input));
            Ok(())
        }
        [cmd, spec, dir] if cmd == "learn" => {
            let r = registry::learn(&read_bounded(spec)?, std::path::Path::new(dir))?;
            println!("id={} reused={} searched={} inspected={} composed={} provider_calls=0", r.id, r.reused, r.searched, r.inspected, r.composed);
            Ok(())
        }
        [cmd, source, limit, query, pins] if cmd == "context" => {
            let budget = limit.parse().map_err(|_| "invalid byte budget")?;
            print!("{}", context::pack(&context::read_source(source)?, query, pins, budget)?);
            Ok(())
        }
        [cmd, source, id, start, end, limit] if cmd == "page" => {
            let start = start.parse().map_err(|_| "invalid start")?;
            let end = end.parse().map_err(|_| "invalid end")?;
            let budget = limit.parse().map_err(|_| "invalid byte budget")?;
            print!("{}", context::page(&context::read_source(source)?, id, start, end, budget)?);
            Ok(())
        }
        [cmd, manifest, limit, query] if cmd == "bundle" => {
            let budget = limit.parse().map_err(|_| "invalid byte budget")?;
            print!("{}", context::bundle_from_manifest(manifest, query, budget)?);
            Ok(())
        }
        [cmd, manifest, alias, id, start, end, limit] if cmd == "bundle-page" => {
            let start = start.parse().map_err(|_| "invalid start")?;
            let end = end.parse().map_err(|_| "invalid end")?;
            let budget = limit.parse().map_err(|_| "invalid byte budget")?;
            print!("{}", context::bundle_page(manifest, alias, id, start, end, budget)?);
            Ok(())
        }
        [cmd, manifest, limit] if cmd == "session" => {
            let budget = limit.parse().map_err(|_| "invalid byte budget")?;
            context::session_cli(manifest, budget)
        }
        [cmd] if cmd == "session-bench" => {
            println!("{}", context::session_bench()?);
            Ok(())
        }
        [cmd] if cmd == "bundle-bench" => {
            println!("{}", context::bundle_bench()?);
            Ok(())
        }
        [cmd] if cmd == "context-bench" => {
            println!("{}", context::bench()?);
            Ok(())
        }
        [cmd, plan, dir, total] if cmd == "autotrain" => {
            let budget = total.parse().map_err(|_| "invalid autotrain budget")?;
            autopilot::train(&read_bounded(plan)?,std::path::Path::new(dir),budget)
        }
        [cmd, dir] if cmd == "autotrain-demo" => autopilot::demo(std::path::Path::new(dir)),
        [cmd, dir] if cmd == "autotrain-bench" => autopilot::bench(std::path::Path::new(dir)),
        [cmd, dir] if cmd == "status" => {
            println!("{}",registry::status(std::path::Path::new(dir))?);
            Ok(())
        }
        [cmd, task] if cmd == "request" => {
            print!("{}", protocol::request(&read_bounded(task)?)?);
            Ok(())
        }
        [cmd, task, proposal, dir] if cmd == "accept" => {
            let spec = protocol::accept(&read_bounded(task)?, &read_bounded(proposal)?)?;
            let r = registry::learn(&spec, std::path::Path::new(dir))?;
            println!("id={} reused={} searched={} inspected={} composed={} provider_calls_in_runtime=0", r.id, r.reused, r.searched, r.inspected, r.composed);
            Ok(())
        }
        [cmd, dir] if cmd == "benchmark" => benchmark::run_bench(std::path::Path::new(dir)),
        [cmd, manifest, dir, total] if cmd == "batch" => {
            let total = total.parse().map_err(|_| "invalid batch budget")?;
            let text = read_bounded(manifest)?;
            let specs = parse_batch(&text, total)?;
            let mut used = 0;
            for (i, spec) in specs.iter().enumerate() {
                let r = registry::learn(spec, std::path::Path::new(dir)).map_err(|e| format!("batch task {}: {e}; earlier tasks may be committed", i+1))?;
                used += r.searched + r.inspected;
                println!("task={} id={} reused={} searched={} inspected={} composed={}", i+1, r.id, r.reused, r.searched, r.inspected, r.composed);
            }
            println!("batch complete: tasks={} candidates={} max={} provider_calls=0", specs.len(), used, total);
            Ok(())
        }
        [cmd, dir, id, input] if cmd == "recall" => {
            println!("{}", registry::recall(std::path::Path::new(dir), id, input)?);
            Ok(())
        }
        [cmd, dir, id] if cmd == "describe" => {
            println!("{}", registry::describe(std::path::Path::new(dir), id)?);
            Ok(())
        }
        _ => Err("usage: exodex-cognitive-compiler compile SPEC ABILITY | apply ABILITY INPUT | learn SPEC REGISTRY | recall REGISTRY ID INPUT | describe REGISTRY ID | batch MANIFEST REGISTRY TOTAL_BUDGET | request TASK | accept TASK PROPOSAL REGISTRY | benchmark NEW_DIRECTORY | context SOURCE BYTES QUERY PINS | page SOURCE ID START END BYTES | context-bench | bundle MANIFEST BYTES QUERY | bundle-page MANIFEST ALIAS ID START END BYTES | bundle-bench | session MANIFEST TOTAL_BYTES | session-bench | autotrain PLAN REGISTRY TOTAL_BUDGET | autotrain-demo REGISTRY | autotrain-bench NEW_DIRECTORY | status REGISTRY | disk-init ROOT | disk-serve ROOT | disk-status ROOT | disk-message ROOT TEXT_FILE | disk-command ROOT COMMAND_FILE | disk-pump ROOT | disk-provider ROOT MODEL | disk-module-status ROOT | disk-module-install ROOT | disk-native-state ROOT | disk-native-message ROOT | disk-native-command ROOT | disk-native-provider ROOT".into()),
    }
}
fn main() -> ExitCode {
    match run(&env::args().skip(1).collect::<Vec<_>>()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => { eprintln!("{e}"); ExitCode::FAILURE }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    const DEMO: &str = include_str!("../examples/log-key.tsv");
    #[test] fn synthesize_and_replay() {
        let s = parse_spec(DEMO).unwrap();
        let a = compile(&s).unwrap();
        assert!(a.evaluated > 100);
        assert!(matches(&a.ops, &s.train));
        assert!(matches(&a.ops, &s.holdout));
        let restored = decode(&encode(&a.ops)).unwrap();
        assert_eq!(apply(&restored, " ERROR:  Disk   Full "), "disk-full");
        assert_eq!(compile(&s).unwrap(), a);
    }
    #[test] fn batch_budget_preflight() {
        let item = "op\tlower\ntrain\tA\ta\nholdout\tB\tb\nbudget\t3";
        let batch = format!("{item}\n%%\n{item}");
        assert_eq!(parse_batch(&batch, 6).unwrap().len(), 2);
        assert!(parse_batch(&batch, 5).is_err());
        assert!(parse_batch(&format!("{item}\n%%\ninvalid"), 6).is_err());
    }
    #[test] fn budget_aborts() {
        let mut s = parse_spec(DEMO).unwrap(); s.budget = 1;
        assert!(compile(&s).unwrap_err().contains("budget"));
    }
    #[test] fn holdout_not_used_for_search() {
        let s = parse_spec("op\tlower\nop\tupper\ntrain\t123\t123\nholdout\tABC\tabc\n").unwrap();
        assert!(compile(&s).unwrap_err().contains("holdout"));
    }
    #[test] fn unknown_ops_rejected() {
        assert!(parse_spec("op\tshell").is_err());
        assert!(decode("EXODEX-ABILITY-1\nshell\n").is_err());
    }
    #[test] fn overlap_rejected() {
        assert!(parse_spec("op\tlower\ntrain\tABC\tabc\nholdout\tABC\tabc").is_err());
    }
    #[test] fn no_solution() {
        let s = parse_spec("op\tlower\ntrain\tA\tz\nholdout\tB\ty\ndepth\t2").unwrap();
        assert!(compile(&s).unwrap_err().contains("exhausted"));
    }
}

