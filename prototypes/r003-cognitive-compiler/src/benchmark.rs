//! Reproducible engineering fixture: CI step names from two real repositories.
use super::*;
use std::{path::Path, time::Instant};
const DATA: &str = include_str!("../examples/ci-steps.tsv");
fn oracle(input: &str) -> String {
    // Independent direct implementation; not expressed using DSL operators.
    input.split_whitespace().map(|word| word.to_ascii_lowercase()).collect::<Vec<_>>().join("-")
}
pub(super) fn cohorts() -> Result<Vec<Vec<String>>> {
    let mut groups = vec![vec![], vec![]];
    for line in DATA.lines().filter(|line| !line.starts_with('#') && !line.is_empty()) {
        let (kind, input) = line.split_once('\t').ok_or("invalid benchmark fixture")?;
        let i = match kind { "exodex" => 0, "exoui" => 1, _ => return Err("unknown cohort".into()) };
        if groups.iter().flatten().any(|x| x == input) { return Err("duplicate fixture input".into()); }
        groups[i].push(input.to_owned());
    }
    if groups.iter().any(|g| g.len() < 4) { return Err("fixture too small".into()); }
    Ok(groups)
}
pub(super) fn spec(inputs: &[String], first: bool) -> String {
    let mut out = String::from("depth\t4\nbudget\t10000\nop\ttrim\nop\tupper\nop\tdash\nop\tunderscore\nop\tlower\nop\tcollapse\n");
    if first {
        // Synthetic guard, excluded from real-corpus metric.
        out.push_str("train\t  TWO   Words  \ttwo-words\n");
    }
    for (i, input) in inputs.iter().enumerate() {
        let kind = if i < 2 { "train" } else { "holdout" };
        out.push_str(&format!("{kind}\t{input}\t{}\n", oracle(input)));
    }
    out
}
pub(super) fn run_bench(root: &Path) -> Result<()> {
    // Refuse reuse of an existing root so a warm run cannot contaminate cold results.
    fs::create_dir(root).map_err(|e| e.to_string())?;
    let g = cohorts()?;
    let specs = [spec(&g[0], true), spec(&g[1], false)];
    let start = Instant::now();
    let mut cold = 0;
    for (i, task) in specs.iter().enumerate() {
        let dir = root.join(format!("cold-{i}"));
        let r = registry::learn(task, &dir)?;
        cold += r.searched + r.inspected;
        for input in &g[i] {
            if registry::recall(&dir, &r.id, input)? != oracle(input) { return Err("cold result mismatch".into()); }
        }
    }
    let cold_us = start.elapsed().as_micros();
    let start = Instant::now();
    let warm_dir = root.join("warm");
    let mut warm = 0;
    let mut transfer = false;
    for (i, task) in specs.iter().enumerate() {
        let r = registry::learn(task, &warm_dir)?;
        warm += r.searched + r.inspected;
        if i == 1 { transfer = r.reused && r.searched == 0; }
        println!("cohort={i} searched={} inspected={} reused={}", r.searched, r.inspected, r.reused);
        for input in &g[i] {
            if registry::recall(&warm_dir, &r.id, input)? != oracle(input) { return Err("warm result mismatch".into()); }
        }
    }
    let warm_us = start.elapsed().as_micros();
    let start = Instant::now();
    let oracle_outputs: Vec<_> = g.iter().flatten().map(|x| oracle(x)).collect();
    std::hint::black_box(&oracle_outputs);
    let direct_us = start.elapsed().as_micros();
    let total = g.iter().map(Vec::len).sum::<usize>();
    if !transfer || warm >= cold { return Err("transfer benchmark did not reduce new candidate evaluations".into()); }
    println!("bench real_labels={total} real_holdout={} cold_candidates={cold} warm_candidates={warm} cold_us={cold_us} warm_us={warm_us} direct_us={direct_us} provider_calls=0 accuracy={total}/{total}", total - 4);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn fixture_independent() {
        let g = cohorts().unwrap();
        assert_eq!((g[0].len(), g[1].len()), (8, 11));
        for (i, inputs) in g.iter().enumerate() {
            let s = parse_spec(&spec(inputs, i==0)).unwrap();
            let a = compile(&s).unwrap();
            assert!(matches(&a.ops, &s.holdout));
        }
    }
}
