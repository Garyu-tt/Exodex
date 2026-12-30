//! Versioned, independently activatable ExoUI modules. A module selects only
//! built-in view/action capabilities; it cannot supply executable code or paths.
use super::*;
use std::path::Path;
const LIMIT:usize=32;
const MAX_MANIFEST:usize=16_384;
const ROOTS:[&str;5]=["home","agents","projects","automations","settings"];
const DEFAULTS:[&str;5]=[
"EXODEX-MODULE-1\nmodule\thome\nrevision\t1\nview\tchat\tChat\tchat\tsend,ask,qualify\nview\tgraph\tConversation graph\tplanned\t\nview\tchanges\tChanges\tjournal\t\nview\tmemory\tMemory\tabilities\t\nview\tautomations\tAutomations\tqueue\t",
"EXODEX-MODULE-1\nmodule\tagents\nrevision\t1\nview\tactive\tActive agents\tprovider\t\nview\tprovider\tProvider\tprovider\tsave-model\nview\thistory\tExecution history\tjournal\t\nview\tteams\tTeams\tplanned\t\nview\ttemplates\tTemplates\tplanned\t",
"EXODEX-MODULE-1\nmodule\tprojects\nrevision\t1\nview\toverview\tWorkspace\tstorage\t\nview\tabilities\tQualified abilities\tabilities\t\nview\ttasks\tTasks\tqueue\t\nview\trepositories\tRepositories\tplanned\t\nview\tfiles\tProject files\tplanned\t\nview\tterminals\tTerminals\tplanned\t\nview\tartifacts\tArtifacts\tplanned\t",
"EXODEX-MODULE-1\nmodule\tautomations\nrevision\t1\nview\tactive\tActive queue\tqueue\tping\nview\ttraining\tTraining\ttraining\tdemo,prepare\nview\thistory\tHistory\tjournal\t\nview\tscheduled\tScheduled\tplanned\t\nview\tworkflows\tWorkflows\tplanned\t\nview\ttriggers\tTriggers\tplanned\t",
"EXODEX-MODULE-1\nmodule\tsettings\nrevision\t1\nview\tproviders\tProviders and models\tprovider\tsave-model\nview\tmodules\tPlugins\tmodules\tinstall-module\nview\tstorage\tStorage\tstorage\t\nview\tappearance\tAppearance\tappearance\ttheme\nview\tdiagnostics\tDiagnostics\tdiagnostics\t\nview\taccounts\tAccounts\tplanned\t\nview\ttools\tTools and MCP\tplanned\t\nview\tpermissions\tPermissions\tplanned\t\nview\tupdates\tUpdates\tplanned\t"
];
#[derive(Debug,Clone,PartialEq,Eq)]
pub(super) struct View{ id:String,label:String,kind:String,actions:String }
#[derive(Debug,Clone,PartialEq,Eq)]
pub(super) struct Module{ id:String,revision:u32,views:Vec<View> }
fn id_ok(s:&str)->bool{!s.is_empty()&&s.len()<=32&&s.bytes().all(|b|b.is_ascii_lowercase()||b.is_ascii_digit()||b==b'-')}
fn label_ok(s:&str)->bool{!s.trim().is_empty()&&s.len()<=96&&!s.chars().any(char::is_control)}
fn allowed(root:&str,kind:&str)->Option<&'static [&'static str]>{
    match(root,kind){
        ("home","chat")=>Some(&["send","ask","qualify"]),
        ("agents"|"settings","provider")=>Some(&["save-model"]),
        ("home"|"projects","abilities")=>Some(&[]),
        ("projects"|"settings","storage")=>Some(&[]),
        ("home"|"agents"|"automations","journal")=>Some(&[]),
        ("home"|"projects"|"automations","queue")=>Some(&["ping"]),
        ("automations","training")=>Some(&["demo","prepare"]),
        ("settings","modules")=>Some(&["install-module"]),
        ("settings","appearance")=>Some(&["theme"]),
        ("settings","diagnostics")=>Some(&[]),
        (_,"planned")=>Some(&[]),
        _=>None,
    }
}
fn parse(raw:&str)->Result<Module>{
    if raw.len()>MAX_MANIFEST{return Err("module manifest exceeds 16384 bytes".into())}
    let mut lines=raw.lines();
    if lines.next()!=Some("EXODEX-MODULE-1"){return Err("module schema mismatch".into())}
    let id=lines.next().and_then(|l|l.strip_prefix("module\t")).ok_or("module ID missing")?;
    if !ROOTS.contains(&id){return Err("unknown root module".into())}
    let rev=lines.next().and_then(|l|l.strip_prefix("revision\t")).ok_or("module revision missing")?;
    let revision=rev.parse::<u32>().map_err(|_|"invalid module revision")?;
    if revision==0||revision>999_999{return Err("module revision out of range".into())}
    let mut views=vec![];
    for line in lines{
        let f:Vec<_>=line.split('\t').collect();
        let ["view",key,label,kind,actions]=f.as_slice() else{return Err("invalid view row".into())};
        if views.len()>=16||!id_ok(key)||!label_ok(label){return Err("invalid view ID, label or count".into())}
        if views.iter().any(|v:&View|v.id==*key){return Err("duplicate view ID".into())}
        let caps=allowed(id,kind).ok_or("view not allowed in module")?;
        let mut seen=vec![];
        if !actions.is_empty(){for a in actions.split(','){
            if !caps.contains(&a)||seen.contains(&a){return Err("unauthorized or duplicate module action".into())}
            seen.push(a);
        }}
        views.push(View{id:key.to_string(),label:label.to_string(),kind:kind.to_string(),actions:actions.to_string()});
    }
    if views.is_empty()||views.iter().all(|v|v.kind=="planned"){return Err("module needs at least one live view".into())}
    if id=="settings"&&!views.iter().any(|v|v.kind=="modules"&&v.actions.split(',').any(|a|a=="install-module")){
        return Err("settings must retain module recovery view".into())
    }
    Ok(Module{id:id.to_string(),revision,views})
}
fn default_modules()->Result<Vec<Module>>{DEFAULTS.iter().map(|raw|parse(raw)).collect()}
fn versions(root:&Path)->Result<Vec<Module>>{
    let dir=root.join("plugins");
    let mut modules=vec![];
    if !dir.exists(){return Ok(modules)}
    if !fs::symlink_metadata(&dir).map_err(|e|e.to_string())?.file_type().is_dir(){return Err("plugins directory invalid".into())}
    for (index,entry) in fs::read_dir(&dir).map_err(|e|e.to_string())?.enumerate(){
        if index>=LIMIT*2{return Err("plugin directory scan limit".into())}
        let e=entry.map_err(|e|e.to_string())?;
        let name=e.file_name();let n=name.to_str().ok_or("invalid plugin filename")?;
        if n.starts_with(".tmp-"){continue}
        if !e.file_type().map_err(|e|e.to_string())?.is_file()||modules.len()>=LIMIT{return Err("plugin history limit or invalid file".into())}
        let mut bytes=vec![];
        fs::File::open(e.path()).map_err(|e|e.to_string())?.take((MAX_MANIFEST+1) as u64).read_to_end(&mut bytes).map_err(|e|e.to_string())?;
        let raw=String::from_utf8(bytes).map_err(|_|"plugin manifest must be UTF-8")?;
        let module=parse(&raw)?;
        if n!=format!("{}-{:06}.txt",module.id,module.revision)||module.revision<=1{return Err("plugin filename/revision mismatch".into())}
        modules.push(module);
    }
    Ok(modules)
}
pub(super) fn active(root:&Path)->Result<Vec<Module>>{
    let mut result=default_modules()?;
    for m in versions(root)?{
        let dst=result.iter_mut().find(|v|v.id==m.id).ok_or("invalid root")?;
        if m.revision>dst.revision{*dst=m;}
    }
    Ok(result)
}
pub(super) fn install(root:&Path,raw:&str)->Result<String>{
    disk::init(root)?;
    let m=parse(raw)?;
    let history=versions(root)?;
    let current=history.iter().filter(|v|v.id==m.id).map(|v|v.revision).max().unwrap_or(1);
    if m.revision<=current{return Err("module revision must increase; rollback is a new revision".into())}
    if history.len()>=LIMIT{return Err("module history full".into())}
    disk::publish(&root.join("plugins").join(format!("{}-{:06}.txt",m.id,m.revision)),raw)?;
    Ok(format!("module={} revision={} installed; no provider calls",m.id,m.revision))
}
pub(super) fn wire(root:&Path)->Result<String>{
    disk::init(root)?;
    let mut out=String::from("EXODEX-MODULES-1\n");
    for m in active(root)?{
        disk::native_row(&mut out,"module",&[&m.id,&m.revision.to_string()]);
        for v in m.views{disk::native_row(&mut out,"view",&[&m.id,&v.id,&v.label,&v.kind,&v.actions]);}
    }
    Ok(out)
}
#[cfg(test)]
mod tests{
    use super::*;
    use std::sync::atomic::{AtomicUsize,Ordering};
    static N:AtomicUsize=AtomicUsize::new(0);
    struct Tmp(std::path::PathBuf);
    impl Tmp{fn new()->Self{let p=env::temp_dir().join(format!("exodex-plugin-{}-{}",std::process::id(),N.fetch_add(1,Ordering::Relaxed)));Self(p)}}
    impl Drop for Tmp{fn drop(&mut self){let _=fs::remove_dir_all(&self.0);}}
    #[test]fn independent_revision_and_restart(){
        let d=Tmp::new();
        let before=active(&d.0).unwrap();
        let update="EXODEX-MODULE-1\nmodule\thome\nrevision\t2\nview\tchat\tNew workspace\tchat\tsend";
        install(&d.0,update).unwrap();
        let after=active(&d.0).unwrap();
        assert_ne!(before[0],after[0]);assert_eq!(before[1..],after[1..]);
        assert_eq!(after[0].views[0].actions,"send");
        assert!(install(&d.0,update).is_err());
        assert_eq!(after,active(&d.0).unwrap());
        assert!(wire(&d.0).unwrap().starts_with("EXODEX-MODULES-1\n"));
    }
    #[test]fn reject_privilege_escalation(){
        let d=Tmp::new();
        for bad in ["chat\tshell","chat\tsend,send","provider\tsave-model","../file\t"]{
            let s=format!("EXODEX-MODULE-1\nmodule\thome\nrevision\t2\nview\tchat\tBad\t{bad}");
            assert!(install(&d.0,&s).is_err());
        }
        assert_eq!(active(&d.0).unwrap(),default_modules().unwrap());
    }
    #[test]fn all_default_roots_and_rollback(){
        let d=Tmp::new();let defaults=default_modules().unwrap();assert_eq!(defaults.len(),5);
        let change=DEFAULTS[3].replace("revision\t1","revision\t2").replace("Training","Local learning");
        install(&d.0,&change).unwrap();
        let revert=DEFAULTS[3].replace("revision\t1","revision\t3");
        install(&d.0,&revert).unwrap();
        assert_eq!(active(&d.0).unwrap()[3].views,defaults[3].views);
    }
}
