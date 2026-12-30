//! Loopback-only disk viewer; no general HTTP or shell execution surface.
use super::*;
use std::{net::{TcpListener,TcpStream},path::{Path,PathBuf},time::Duration};
const PAGE:&str=include_str!("viewer.html");
const ENGINE:&str=include_str!(concat!(env!("OUT_DIR"),"/frontear-engine.js"));
const VERIFY:&str=include_str!(concat!(env!("OUT_DIR"),"/frontear-verify.js"));
const HEADER_MAX:usize=8192;

fn respond(stream:&mut TcpStream,status:&str,mime:&str,body:&str)->std::io::Result<()>{
    write!(stream,"HTTP/1.1 {status}\r\nContent-Type: {mime}\r\nContent-Length: {}\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; object-src 'none'; frame-ancestors 'none'\r\n\r\n",body.len())?;
    stream.write_all(body.as_bytes())
}
fn request(stream:&mut TcpStream,root:&Path,host:&str)->Result<(&'static str,&'static str,String)>{
    let mut data=vec![];let mut buffer=[0u8;2048];
    let end=loop{
        if let Some(i)=data.windows(4).position(|x|x==b"\r\n\r\n"){break i+4}
        if data.len()>=HEADER_MAX{return Err("HTTP header too large".into())}
        let n=stream.read(&mut buffer).map_err(|e|e.to_string())?;
        if n==0{return Err("short HTTP header".into())}data.extend_from_slice(&buffer[..n]);
    };
    if end>HEADER_MAX{return Err("HTTP header too large".into())}
    let header=std::str::from_utf8(&data[..end-4]).map_err(|_|"bad header")?;
    let mut lines=header.split("\r\n");
    let start=lines.next().ok_or("missing request")?;
    let mut parts=start.split(' ');
    let method=parts.next().ok_or("missing method")?.to_string();
    let route=parts.next().ok_or("missing route")?.to_string();
    if parts.next()!=Some("HTTP/1.1")||parts.next().is_some(){return Err("unsupported HTTP version".into())}
    let mut h=std::collections::BTreeMap::new();
    for line in lines{
        let (name,value)=line.split_once(':').ok_or("bad header field")?;
        let key=name.to_ascii_lowercase();
        if h.insert(key,value.trim()).is_some(){return Err("duplicate header".into())}
    }
    if h.get("host").copied()!=Some(host)||h.contains_key("transfer-encoding"){return Err("invalid local host/header".into())}
    let n=h.get("content-length").map(|v|v.parse::<usize>().map_err(|_|"bad content length")).transpose()?.unwrap_or(0);
    if n>MAX_BYTES{return Err("HTTP body too large".into())}
    if method=="POST"{
        let origin=format!("http://{host}");
        if h.get("origin").copied()!=Some(origin.as_str())||h.get("x-exodex-local").copied()!=Some("1"){
            return Ok(("403 Forbidden","text/plain; charset=utf-8","Local same-origin request required".into()))
        }
    }else if method!="GET"||n!=0{return Err("method not supported".into())}
    drop(h);
    while data.len()<end+n{
        let left=(end+n-data.len()).min(buffer.len());
        let got=stream.read(&mut buffer[..left]).map_err(|e|e.to_string())?;
        if got==0{return Err("short HTTP body".into())}data.extend_from_slice(&buffer[..got]);
    }
    let body=std::str::from_utf8(&data[end..end+n]).map_err(|_|"request body is not UTF-8")?;
    let json_type="application/json; charset=utf-8";
    match (method.as_str(),route.as_str()){
        ("GET","/")=>Ok(("200 OK","text/html; charset=utf-8",PAGE.into())),
        ("GET","/api/state")=>Ok(("200 OK",json_type,disk::state(root)?)),
        ("GET","/engine.js") if !ENGINE.is_empty()=>Ok(("200 OK","text/javascript; charset=utf-8",ENGINE.into())),
        ("GET","/verify.js") if !VERIFY.is_empty()=>Ok(("200 OK","text/javascript; charset=utf-8",VERIFY.into())),
        ("POST","/api/message")=>Ok(("200 OK",json_type,format!(r#"{{"id":{}}}"#,disk::json(&disk::message(root,body)?)))),
        ("POST","/api/command")=>Ok(("200 OK",json_type,format!(r#"{{"id":{}}}"#,disk::json(&disk::enqueue(root,body)?)))),
        _=>Ok(("404 Not Found","text/plain; charset=utf-8","Not found".into()))
    }
}
fn connection(mut stream:TcpStream,root:&Path,host:&str){
    let _=stream.set_read_timeout(Some(Duration::from_secs(3)));
    let _=stream.set_write_timeout(Some(Duration::from_secs(3)));
    match request(&mut stream,root,host){
        Ok((code,mime,body))=>{let _=respond(&mut stream,code,mime,&body);}
        Err(e)=>{let _=respond(&mut stream,"400 Bad Request","text/plain; charset=utf-8",&e);}
    }
}
pub(super) fn serve(root:PathBuf,open:bool)->Result<()>{
    disk::init(&root)?;
    let listener=TcpListener::bind(("127.0.0.1",0)).map_err(|e|e.to_string())?;
    let host=listener.local_addr().map_err(|e|e.to_string())?.to_string();
    let url=format!("http://{host}/");
    println!("EXODEX_VIEWER {url}");std::io::stdout().flush().map_err(|e|e.to_string())?;
    if open{
        let result=if cfg!(windows){std::process::Command::new("explorer.exe").arg(&url).spawn()}
        else{std::process::Command::new("xdg-open").arg(&url).spawn()};
        if let Err(e)=result{eprintln!("Open {url} in a browser: {e}")}
    }
    let worker_root=root.clone();
    std::thread::spawn(move||loop{
        if let Err(e)=disk::pump(&worker_root){eprintln!("disk worker: {e}");std::thread::sleep(Duration::from_secs(3))}
        else{std::thread::sleep(Duration::from_millis(500))}
    });
    for stream in listener.incoming(){
        match stream{Ok(s)=>connection(s,&root,&host),Err(e)=>return Err(e.to_string())}
    }
    Ok(())
}
