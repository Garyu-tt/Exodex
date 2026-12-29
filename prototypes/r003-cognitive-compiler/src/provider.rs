//! Explicit local Codex adapter. No secret access, provider fallback or retries.
use super::*;
use std::{path::Path,process::{Command,Stdio},time::{Duration,Instant}};
const STREAM_MAX:usize=256*1024;
const STDERR_MAX:usize=64*1024;
pub(super) fn valid_model(s:&str)->bool{
    !s.is_empty()&&s.len()<=64&&s.bytes().all(|b|b.is_ascii_alphanumeric()||matches!(b,b'-'|b'.'|b'_'))
}
fn capture(mut r:impl Read,limit:usize)->std::io::Result<(Vec<u8>,bool)>{
    let mut out=Vec::new();let mut buf=[0;4096];let mut overflow=false;
    loop{let n=r.read(&mut buf)?;if n==0{break}let keep=n.min(limit.saturating_sub(out.len()));out.extend_from_slice(&buf[..keep]);overflow|=keep<n;}
    Ok((out,overflow))
}
fn category(stderr:&str)->&'static str{
    let s=stderr.to_ascii_lowercase();
    if s.contains("model_not_found")||s.contains("model_not_in_accessible_catalog")||s.contains("model is not supported"){"model unavailable for account"}
    else if s.contains("429")||s.contains("usage limit")||s.contains("rate limit"){"account or rate limit"}
    else if s.contains("403")||s.contains("forbidden"){"provider access forbidden"}
    else if s.contains("401")||s.contains("unauthorized")||s.contains("not logged in"){"authentication required"}
    else if s.contains("sandbox")&&(s.contains("failed")||s.contains("denied")){"sandbox or permission failure"}
    else if s.contains("unexpected argument")||s.contains("invalid value"){"CLI argument rejected"}
    else{"unclassified failure"}
}
// Narrow JSON object field reader for official JSONL event audit. It scans
// strings with escapes and nested values, never searches model text for event
// names. Every consumer uses exact ASCII protocol keys and values.
fn ws(b:&[u8],i:&mut usize){while b.get(*i).is_some_and(u8::is_ascii_whitespace){*i+=1}}
fn quoted(b:&[u8],i:&mut usize)->Result<()>{
    if b.get(*i)!=Some(&b'"'){return Err("expected JSON string".into())}
    *i+=1;
    while let Some(&c)=b.get(*i){
        *i+=1;
        match c{
            b'"'=>return Ok(()),
            b'\\'=>{
                let x=*b.get(*i).ok_or("truncated JSON escape")?;*i+=1;
                match x{b'u'=>{for _ in 0..4{if !b.get(*i).is_some_and(u8::is_ascii_hexdigit){return Err("invalid JSON escape".into())}*i+=1}},
                    b'"'|b'\\'|b'/'|b'b'|b'f'|b'n'|b'r'|b't'=>{},_=>return Err("invalid JSON escape".into())}
            }
            0..=31=>return Err("invalid JSON control".into()),_=>{}
        }
    }Err("unterminated JSON string".into())
}
fn val(b:&[u8],i:&mut usize,depth:usize)->Result<()>{
    if depth>32{return Err("JSON nesting limit".into())}ws(b,i);
    match b.get(*i){
        Some(b'"')=>quoted(b,i),
        Some(b'{')|Some(b'[')=>{
            let object=b[*i]==b'{';let close=if object{b'}'}else{b']'};*i+=1;ws(b,i);
            if b.get(*i)==Some(&close){*i+=1;return Ok(())}
            loop{if object{quoted(b,i)?;ws(b,i);if b.get(*i)!=Some(&b':'){return Err("missing colon".into())}*i+=1}
                val(b,i,depth+1)?;ws(b,i);
                if b.get(*i)==Some(&close){*i+=1;return Ok(())}
                if b.get(*i)!=Some(&b','){return Err("invalid JSON delimiter".into())}*i+=1;ws(b,i);
            }
        },
        Some(_)=>{
            let start=*i;while let Some(&c)=b.get(*i){if c.is_ascii_whitespace()||matches!(c,b','|b'}'|b']'){break}*i+=1}
            let scalar=std::str::from_utf8(&b[start..*i]).map_err(|_|"invalid JSON UTF-8")?;
            if matches!(scalar,"true"|"false"|"null")||(scalar.parse::<f64>().is_ok()&&scalar.bytes().all(|c|c.is_ascii_digit()||matches!(c,b'-'|b'+'|b'.'|b'e'|b'E'))){Ok(())}else{Err("invalid JSON scalar".into())}
        },None=>Err("missing JSON value".into())
    }
}
fn field<'a>(s:&'a str,key:&str)->Result<Option<&'a str>>{
    let b=s.as_bytes();let mut i=0;ws(b,&mut i);if b.get(i)!=Some(&b'{'){return Err("expected JSON object".into())}i+=1;ws(b,&mut i);
    let mut found=None;
    if b.get(i)==Some(&b'}'){i+=1}else{loop{
        let start=i;quoted(b,&mut i)?;let name=&s[start+1..i-1];
        if name.contains('\\'){return Err("escaped JSON event key".into())}
        ws(b,&mut i);if b.get(i)!=Some(&b':'){return Err("missing colon".into())}i+=1;ws(b,&mut i);
        let start=i;val(b,&mut i,0)?;
        if name==key{if found.is_some(){return Err("duplicate JSON event field".into())}found=Some(&s[start..i])}
        ws(b,&mut i);if b.get(i)==Some(&b'}'){i+=1;break}
        if b.get(i)!=Some(&b','){return Err("invalid JSON object".into())}i+=1;ws(b,&mut i);
    }}
    ws(b,&mut i);if i!=b.len(){return Err("trailing JSON bytes".into())}Ok(found)
}
fn name<'a>(s:&'a str,key:&str)->Result<&'a str>{
    let v=field(s,key)?.ok_or("missing JSON event field")?;
    let t=v.strip_prefix('"').and_then(|v|v.strip_suffix('"')).ok_or("event type is not a string")?;
    if t.is_empty()||t.len()>64||!t.bytes().all(|x|x.is_ascii_alphanumeric()||matches!(x,b'.'|b'_'|b'-')){return Err("invalid event name".into())}
    Ok(t)
}
#[derive(Debug,PartialEq,Eq)]
pub(super) struct Usage{pub input:u64,pub cached:u64,pub output:u64}
impl Usage{pub(super) fn summary(&self)->String{format!("input_tokens={} cached_input_tokens={} output_tokens={}",self.input,self.cached,self.output)}}
fn number(s:&str,k:&str)->Result<u64>{field(s,k)?.ok_or("missing usage counter")?.parse().map_err(|_|"invalid usage counter".into())}
fn audit(s:&str)->Result<Usage>{
    let mut completed=None;let mut started=0;let mut messages=0;let mut denied=std::collections::BTreeSet::new();
    for line in s.lines().filter(|l|!l.trim().is_empty()){
        if completed.is_some(){return Err("events after completed turn".into())}
        match name(line,"type")?{
            "thread.started"=>{},
            "turn.started"=>{started+=1;if started!=1{return Err("multiple provider turns".into())}},
            "item.started"|"item.updated"|"item.completed"=>{
                let item=field(line,"item")?.ok_or("missing event item")?;
                match name(item,"type")?{
                    "reasoning"|"todo_list"=>{},
                    "agent_message"=>{if name(line,"type")?=="item.completed"{messages+=1}},
                    other=>{denied.insert(other.to_string());}
                }
            },
            "turn.completed"=>{
                let u=field(line,"usage")?.ok_or("missing provider usage")?;
                let input=number(u,"input_tokens")?;let cached=number(u,"cached_input_tokens")?;let output=number(u,"output_tokens")?;
                if cached>input{return Err("invalid cached token counter".into())}
                completed=Some(Usage{input,cached,output});
            },
            "error"|"turn.failed"=>return Err("provider reported failure".into()),
            other=>{denied.insert(format!("event:{other}"));}
        }
    }
    let usage=completed.ok_or("missing completed provider turn")?;
    if !denied.is_empty(){return Err(format!("disallowed provider event types={}; {}; output rejected",denied.into_iter().collect::<Vec<_>>().join(","),usage.summary()))}
    if started!=1||messages==0{return Err("missing completed provider response".into())}
    Ok(usage)
}

// Strictly local metadata calls. No model turn is started. The JSON from
// mcp list may describe credentials; it is bounded, parsed only for name and
// enabled, and never written to disk, logs or the model's prompt.
fn metadata(work:&Path,extra:&[String])->Result<String>{
    let mut child=Command::new(if cfg!(windows){"codex.exe"}else{"codex"})
        .args(["mcp","list","--json"]).args(extra).current_dir(work)
        .stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null())
        .spawn().map_err(|_|"cannot inspect configured MCP servers")?;
    let pipe=child.stdout.take().ok_or("MCP list stdout unavailable")?;
    let out=std::thread::spawn(move||capture(pipe,STREAM_MAX));
    let start=Instant::now();
    let status=loop{match child.try_wait().map_err(|e|e.to_string())?{
        Some(s)=>break s,
        None if start.elapsed()>Duration::from_secs(10)=>{let _=child.kill();let _=child.wait();return Err("MCP preflight timed out".into())},
        None=>std::thread::sleep(Duration::from_millis(50))
    }};
    if !status.success(){return Err("MCP preflight configuration failed; no model invocation".into())}
    let t=Instant::now();
    while !out.is_finished(){if t.elapsed()>Duration::from_secs(2){return Err("MCP preflight stream did not close".into())}std::thread::sleep(Duration::from_millis(50))}
    let (out,overflow)=out.join().map_err(|_|"MCP preflight reader failed")?.map_err(|e|e.to_string())?;
    if overflow{return Err("MCP catalog exceeded limit".into())}
    String::from_utf8(out).map_err(|_|"MCP catalog invalid UTF-8".into())
}
fn mcp_servers(s:&str)->Result<Vec<(String,bool)>>{
    let b=s.as_bytes();let mut i=0;ws(b,&mut i);if b.get(i)!=Some(&b'['){return Err("expected MCP catalog array".into())}i+=1;ws(b,&mut i);
    let mut records:Vec<(String,bool)>=vec![];
    if b.get(i)==Some(&b']'){i+=1}else{loop{
        let start=i;val(b,&mut i,0)?;let item=&s[start..i];
        let n=name(item,"name")?;
        if n.len()>64||!n.bytes().all(|x|x.is_ascii_alphanumeric()||matches!(x,b'-'|b'_'))||records.iter().any(|(prior,_)|prior==n){
            return Err("unsupported or duplicate MCP name".into())
        }
        let enabled=match field(item,"enabled")?{Some("true")=>true,Some("false")=>false,_=>return Err("MCP enablement unknown".into())};
        records.push((n.to_string(),enabled));
        if records.len()>32{return Err("MCP server count exceeded".into())}
        ws(b,&mut i);if b.get(i)==Some(&b']'){i+=1;break}
        if b.get(i)!=Some(&b','){return Err("bad MCP catalog delimiter".into())}i+=1;ws(b,&mut i);
    }}
    ws(b,&mut i);if i!=b.len(){return Err("trailing MCP catalog bytes".into())}Ok(records)
}
fn restrictions(work:&Path)->Result<Vec<String>>{
    let base=vec!["--disable".into(),"shell_tool".into(),"--disable".into(),"multi_agent".into(),"-c".into(),"web_search=disabled".into()];
    let servers=mcp_servers(&metadata(work,&base)?)?;
    let mut args=base;
    for (name,enabled) in servers{if enabled{
        // A disabled inert transport is required for plugin-defined servers
        // on CLI 0.144.4. It is never launched; global config is untouched.
        args.push("-c".into());
        args.push(format!("mcp_servers.{name}={{command='exodex-disabled',enabled=false}}"));
    }}
    let verified=mcp_servers(&metadata(work,&args)?)?;
    if verified.iter().any(|(_,enabled)|*enabled){return Err("MCP servers remain enabled; no model invocation".into())}
    Ok(args)
}

pub(super) struct Response{pub text:String,pub usage:Usage}
pub(super) fn call(model:&str,work:&Path,output:&Path,prompt:&str)->Result<Response>{
    if !valid_model(model)||prompt.len()>MAX_BYTES{return Err("invalid provider model or prompt budget".into())}
    if output.exists(){return Err("provider output already exists; no retry".into())}
    fs::create_dir(work).map_err(|e|e.to_string())?;
    let restrictions=restrictions(work)?;
    let mut child=Command::new(if cfg!(windows){"codex.exe"}else{"codex"})
      .arg("exec").args(&restrictions).args(["--sandbox","read-only","--skip-git-repo-check","--ephemeral","--color","never","--json","--model",model,"--cd"])
      .arg(work).arg("--output-last-message").arg(output).arg("-")
      .current_dir(work).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().map_err(|e|format!("Codex launch failed: {e}"))?;
    let mut stdin=child.stdin.take().ok_or("Codex stdin unavailable")?;
    let stdout=child.stdout.take().ok_or("Codex stdout unavailable")?;
    let stderr=child.stderr.take().ok_or("Codex stderr unavailable")?;
    let payload=prompt.as_bytes().to_vec();
    let writer=std::thread::spawn(move||stdin.write_all(&payload));
    let out=std::thread::spawn(move||capture(stdout,STREAM_MAX));
    let err=std::thread::spawn(move||capture(stderr,STDERR_MAX));
    let start=Instant::now();
    let status=loop{match child.try_wait().map_err(|e|e.to_string())?{
        Some(s)=>break s,
        None if start.elapsed()>Duration::from_secs(90)=>{let _=child.kill();let _=child.wait();return Err("Codex timed out; no automatic retry".into())},
        None=>std::thread::sleep(Duration::from_millis(150))
    }};
    let drain_start=Instant::now();
    while !(writer.is_finished()&&out.is_finished()&&err.is_finished()){
        if drain_start.elapsed()>Duration::from_secs(5){return Err("provider streams did not close; no publication".into())}
        std::thread::sleep(Duration::from_millis(50));
    }
    let wrote=writer.join().map_err(|_|"provider stdin writer failed")?;
    let (out,overflow)=out.join().map_err(|_|"provider stdout reader failed")?.map_err(|e|e.to_string())?;
    let (err,_)=err.join().map_err(|_|"provider stderr reader failed")?.map_err(|e|e.to_string())?;
    if !status.success(){let mut diagnostic=err;diagnostic.extend_from_slice(&out);return Err(format!("Codex failed ({status}); model={model}; {}; no automatic retry",category(&String::from_utf8_lossy(&diagnostic))))}
    wrote.map_err(|_|"provider prompt write failed")?;
    if overflow{return Err("provider event stream exceeded limit; no publication".into())}
    let usage=audit(std::str::from_utf8(&out).map_err(|_|"invalid provider event UTF-8")?)?;
    let text=super::disk::read_provider_reply(output)?;
    let _=fs::remove_file(output);let _=fs::remove_dir(work);
    Ok(Response{text,usage})
}
#[cfg(test)]
mod tests{
    use super::*;
    const OK:&str=r#"{"type":"thread.started","thread_id":"x"}
{"type":"turn.started"}
{"type":"item.completed","item":{"id":"x","type":"agent_message","text":"a fake \"type\":\"command_execution\" string"}}
{"type":"turn.completed","usage":{"input_tokens":70,"cached_input_tokens":20,"output_tokens":5}}"#;
    #[test]fn audited_usage_and_escaped_message(){assert_eq!(audit(OK).unwrap(),Usage{input:70,cached:20,output:5})}
    #[test]fn rejects_tool_events_and_incomplete_turn(){
        let err=audit(&OK.replace(r#""type":"agent_message""#,r#""type":"command_execution""#)).unwrap_err();
        assert!(err.contains("command_execution")&&err.contains("input_tokens=70"));
        assert!(audit(&OK.replace(r#""type":"agent_message""#,r#""type":"mcp_tool_call""#)).is_err());
        assert!(audit(OK.lines().take(3).collect::<Vec<_>>().join("\n").as_str()).is_err());
        assert!(audit(&OK.replace(r#""cached_input_tokens":20"#,r#""cached_input_tokens":90"#)).is_err());
    }
    #[test]fn exact_model_and_safe_diagnostics(){
        assert!(valid_model("gpt-5.6-luna"));assert!(!valid_model("--model gpt"));assert!(!valid_model("a/b"));
        assert_eq!(category("model_not_in_accessible_catalog secret"),"model unavailable for account");
        assert_eq!(category("HTTP 403 secret"),"provider access forbidden");
    }
    #[test]fn benign_todo_list_and_catalog_parser(){
        let mut stream=OK.lines().collect::<Vec<_>>();
        stream.insert(2,r#"{"type":"item.started","item":{"id":"todo","type":"todo_list","items":[]}}"#);
        assert!(audit(&stream.join("\n")).is_ok());
        let entries=mcp_servers(r#"[{"name":"chrome-local","enabled":true,"env":{"SECRET":"not logged"}},{"name":"empty","enabled":false}]"#).unwrap();
        assert_eq!(entries,vec![("chrome-local".into(),true),("empty".into(),false)]);
        assert!(mcp_servers(r#"[{"name":"x.y","enabled":true}]"#).is_err());
        assert!(mcp_servers(r#"[{"name":"x","enabled":true},{"name":"x","enabled":false}]"#).is_err());
    }

}
