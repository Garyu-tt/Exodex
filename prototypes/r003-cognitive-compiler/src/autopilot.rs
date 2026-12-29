//! Bounded autonomous training cycle over an operator-authorized task plan.
//! Accepted abilities are both the knowledge base and the primitive-order policy.
use super::*;
use std::path::Path;

struct RunSummary {
    receipts: Vec<registry::Receipt>,
    holdout: usize,
}
impl RunSummary {
    fn candidates(&self) -> usize { self.receipts.iter().map(|r| r.searched+r.inspected).sum() }
    fn report(&self, budget: usize) {
        let reused = self.receipts.iter().filter(|r| r.reused).count();
        let policy_tasks = self.receipts.iter().filter(|r| r.policy_traces > 0).count();
        println!("autotrain tasks={} reused={reused} new={} candidates={} budget={budget} policy_tasks={policy_tasks} holdout={}/{} provider_calls=0",
            self.receipts.len(), self.receipts.len()-reused, self.candidates(), self.holdout,self.holdout);
    }
}

fn execute(plan: &str, dir: &Path, budget: usize, adaptive: bool) -> Result<RunSummary> {
    // Validate every task and the sum of declared budgets before any writes.
    let specs = parse_batch(plan,budget)?;
    let mut summary = RunSummary { receipts: vec![], holdout: 0 };
    for (i, task) in specs.iter().enumerate() {
        let s = parse_spec(task)?;
        let r = (if adaptive { registry::learn_adaptive(task,dir) } else { registry::learn(task,dir) })
            .map_err(|e| format!("autotrain stopped at task {}: {e}; earlier qualifications remain",i+1))?;
        // Independent original holdout is an acceptance gate, not a search or
        // retry signal; replay the published program against it before reporting.
        for (input, expected) in &s.holdout {
            if registry::recall(dir,&r.id,input)? != *expected { return Err("published ability failed replay".into()); }
            summary.holdout += 1;
        }
        println!("autotrain_task={} id={} reused={} searched={} inspected={} composed={} policy_traces={}",
            i+1,r.id,r.reused,r.searched,r.inspected,r.composed,r.policy_traces);
        summary.receipts.push(r);
    }
    if summary.candidates() > budget { return Err("autotrain accounting exceeds budget".into()); }
    Ok(summary)
}

pub(super) fn train(plan: &str, dir: &Path, budget: usize) -> Result<()> {
    execute(plan,dir,budget,true)?.report(budget);
    Ok(())
}

const DEMO_BUDGET: usize = 6000;
fn snake_oracle(input: &str) -> String {
    input.split_whitespace().map(str::to_ascii_lowercase).collect::<Vec<_>>().join("_")
}
fn demo_plan() -> Result<String> {
    let g = benchmark::cohorts()?;
    // First cohort learns a dash-based diagnostic key; the new cohort requires
    // underscore instead, a primitive not used by the first learned program.
    let seed = benchmark::spec(&g[0],true).replace("budget\t10000","budget\t3000");
    let mut target = String::from("depth\t4\nbudget\t3000\nop\ttrim\nop\tupper\nop\tunderscore\nop\tlower\nop\tcollapse\ntrain\t  THREE   Words  \tthree_words\n");
    for (i,input) in g[1].iter().enumerate() {
        let kind = if i<2 { "train" } else { "holdout" };
        target.push_str(&format!("{kind}\t{input}\t{}\n",snake_oracle(input)));
    }
    Ok(format!("{}\n%%\n{}",seed.trim_end_matches('\n'),target))
}

pub(super) fn demo(dir: &Path) -> Result<()> {
    train(&demo_plan()?, dir, DEMO_BUDGET)
}

pub(super) fn bench(root: &Path) -> Result<()> {
    // Separate equal-budget registries, same seed and target tasks. The only
    // difference is learned primitive ordering; cross-task reuse/composition
    // are enabled in both. Existing directories are refused.
    fs::create_dir(root).map_err(|e| e.to_string())?;
    let plan = demo_plan()?;
    let fixed_dir = root.join("fixed");
    let adaptive_dir = root.join("adaptive");
    let fixed = execute(&plan,&fixed_dir,DEMO_BUDGET,false)?;
    let adaptive = execute(&plan,&adaptive_dir,DEMO_BUDGET,true)?;
    let a = &adaptive.receipts[1];
    let f = &fixed.receipts[1];
    let a_cost = a.searched+a.inspected;
    let f_cost = f.searched+f.inspected;
    if adaptive.receipts[0].searched != fixed.receipts[0].searched ||
        a.reused || f.reused || a.policy_traces == 0 || a_cost >= f_cost ||
        adaptive.holdout != fixed.holdout {
        return Err("adaptive search benchmark did not establish novel-task gain".into());
    }
    // Independently evaluate both programs on every real CI label from their
    // own cohort, including held-out cases; the synthetic guards are extra.
    let g = benchmark::cohorts()?;
    let mut real = 0;
    for (i,inputs) in g.iter().enumerate() {
        for input in inputs {
            let expected = if i==0 { input.split_whitespace().map(str::to_ascii_lowercase).collect::<Vec<_>>().join("-") } else { snake_oracle(input) };
            if registry::recall(&fixed_dir,&fixed.receipts[i].id,input)? != expected ||
                registry::recall(&adaptive_dir,&adaptive.receipts[i].id,input)? != expected {
                return Err("autotrain independent oracle mismatch".into());
            }
            real+=1;
        }
    }
    // A new invocation can use the persisted qualified programs without
    // synthesizing or relearning any exact task from this plan.
    let replay = execute(&plan,&adaptive_dir,DEMO_BUDGET,true)?;
    if replay.candidates()!=0 || replay.receipts.iter().zip(&adaptive.receipts).any(|(x,y)| x.id!=y.id) {
        return Err("autotrain restart failed replay".into());
    }
    println!("autotrain_bench real_labels={real} real_holdout={} fixed_novel_candidates={f_cost} adaptive_novel_candidates={a_cost} fixed_total={} adaptive_total={} learned_traces={} restart_candidates={} coverage={real}/{real} provider_calls=0",
        adaptive.holdout,fixed.candidates(),adaptive.candidates(),a.policy_traces,replay.candidates());
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    static NEXT: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);
    struct Scratch(std::path::PathBuf);
    impl Scratch {
        fn new() -> Self {
            let path=env::temp_dir().join(format!("exodex-autotrain-{}-{}",std::process::id(),NEXT.fetch_add(1,std::sync::atomic::Ordering::Relaxed)));
            fs::create_dir(&path).unwrap();
            Self(path)
        }
    }
    impl Drop for Scratch { fn drop(&mut self) { let _=fs::remove_dir_all(&self.0); } }
    #[test]
    fn novel_task_improves_and_restart_reuses() {
        let d=Scratch::new();
        bench(&d.0.join("bench")).unwrap();
    }
    #[test]
    fn plan_preflight_prevents_partial_writes() {
        let d=Scratch::new();
        let registry=d.0.join("registry");
        let bad=format!("{}\n%%\ninvalid",demo_plan().unwrap());
        assert!(train(&bad,&registry,DEMO_BUDGET).is_err());
        assert!(!registry.exists());
        assert!(train(&demo_plan().unwrap(),&registry,1).is_err());
        assert!(!registry.exists());
    }
    #[test]
    fn rejected_holdout_never_publishes() {
        let d=Scratch::new();
        let task="op\tlower\ntrain\tAAA\taaa\nholdout\tBBB\twrong\nbudget\t4";
        assert!(train(task,&d.0,4).unwrap_err().contains("holdout"));
        assert_eq!(fs::read_dir(&d.0).unwrap().count(),0);
    }
    #[test]
    fn typed_status_uses_validated_registry() {
        let d=Scratch::new();
        demo(&d.0).unwrap();
        let status=registry::status(&d.0).unwrap();
        assert!(status.contains(r#""schema":"EXODEX-FRONTEAR-1""#));
        assert!(status.contains(r#""value":2"#));
        assert_eq!(status.matches(r#""tag":"abilities""#).count(),2);
    }
}
