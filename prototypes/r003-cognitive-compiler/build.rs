use std::{env,fs,path::PathBuf};
fn main(){
    println!("cargo:rerun-if-env-changed=EXODEX_FRONTEAR_DIR");
    let out=PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let root=env::var_os("EXODEX_FRONTEAR_DIR").map(PathBuf::from);
    for (file,target) in [("engine.js","frontear-engine.js"),("verify.js","frontear-verify.js")]{
        let content=if let Some(r)=&root{
            let source=r.join("src").join(file);
            println!("cargo:rerun-if-changed={}",source.display());
            fs::read_to_string(source).expect("configured Frontear source missing")
        }else{String::new()};
        fs::write(out.join(target),content).unwrap();
    }
}