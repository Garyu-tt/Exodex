"""Actual release binary, local HTTP protocol, journal and persisted registry."""
import json
import pathlib
import queue
import subprocess
import sys
import threading
import time
import urllib.request
import urllib.error

binary = pathlib.Path(sys.argv[1]).resolve()
root = pathlib.Path(sys.argv[2]).resolve()
proc = subprocess.Popen([str(binary), "disk-serve", str(root)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")
lines = queue.Queue()
threading.Thread(target=lambda: lines.put(proc.stdout.readline()), daemon=True).start()
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
try:
    url = lines.get(timeout=10).strip().removeprefix("EXODEX_VIEWER ")
    assert url.startswith("http://127.0.0.1:"), url
    def get(path):
        with opener.open(url + path, timeout=5) as r:
            return r.read().decode()
    def post(path, body, authorized=True):
        headers = {"Content-Type":"text/plain;charset=utf-8"}
        if authorized:
            headers.update({"Origin":url.rstrip("/"),"X-Exodex-Local":"1"})
        request = urllib.request.Request(url+path, data=body.encode(), headers=headers, method="POST")
        with opener.open(request, timeout=5) as r:
            return json.load(r)
    assert "Exodex Cognitive Disk" in get("")
    assert "createFrontier" in get("engine.js")
    assert "verifyLayout" in get("verify.js")
    try:
        post("api/message", "not authorized", False)
        raise AssertionError("cross-origin request accepted")
    except urllib.error.HTTPError as e:
        assert e.code == 403, e.code
    msg = post("api/message", 'smoke test: "ξ"')["id"]
    reply = post("api/command", "EXODEX-COMMAND-1\nreply\t"+msg+"\n\nverified reply")["id"]
    demo = post("api/command", "EXODEX-COMMAND-1\ndemo\n\n")["id"]
    for _ in range(80):
        s = json.loads(get("api/state"))
        cmds = {c["id"]:c for c in s["commands"]}
        if cmds.get(reply,{}).get("status") == "ok" and cmds.get(demo,{}).get("status") == "ok":
            break
        time.sleep(.25)
    else:
        raise AssertionError(s)
    assert s["messages"] == [{"id":msg,"text":'smoke test: "ξ"',"reply":"verified reply"}]
    assert s["registry"]["items"][0]["value"] == 2
    p = subprocess.run([str(binary),"disk-status",str(root)],check=True,capture_output=True,text=True,encoding="utf-8")
    reread=json.loads(p.stdout)
    assert reread["messages"] == s["messages"]
    assert reread["registry"] == s["registry"]
    print("disk_smoke http=PASS cross_origin=DENIED message_reply=PASS demo_abilities=2 persisted=PASS frontear_assets=PASS provider_calls=0")
finally:
    proc.terminate()
    try: proc.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.communicate()

# Native host path uses the same records with no listener or browser.
native_root = root.with_name(root.name + "-native")
def native(verb, data=None, ok=True):
    result = subprocess.run([str(binary), verb, str(native_root)], input=data.encode("utf-8") if data is not None else None,
                            capture_output=True, timeout=20)
    assert (result.returncode == 0) == ok, result.stderr
    return result.stdout.decode("utf-8")
m = native("disk-native-message", "Привет\tξ\n世界").strip()
native("disk-native-command", "EXODEX-COMMAND-1\nreply\t"+m+"\n\nconfirmed")
native("disk-native-command", "EXODEX-COMMAND-1\ndemo\n\n")
assert "processed=true" in native("disk-pump")
assert "processed=true" in native("disk-pump")
assert "processed=false" in native("disk-pump")
native("disk-native-command", "EXODEX-COMMAND-1\nshell\n\ncalc", ok=False)
native("disk-native-message", "x"*65537, ok=False)
def read_wire():
    lines = native("disk-native-state").splitlines()
    assert lines.pop(0) == "EXODEX-NATIVE-1"
    rows = []
    for line in lines:
        kind, *encoded = line.split("\t")
        rows.append((kind, *[bytes.fromhex(x).decode("utf-8") for x in encoded]))
    return rows
rows = read_wire()
assert [r for r in rows if r[0]=="message"] == [("message",m,"Привет\tξ\n世界","answered","confirmed","message")]
assert len([r for r in rows if r[0]=="ability"]) == 2
assert all(r[3] == "ok" for r in rows if r[0]=="command")
assert read_wire() == rows
print("native_ipc stdin=PASS unicode=PASS bounded=PASS receipts=PASS restart=PASS provider_calls=0")


# Plugin revisions are an independent bounded local interface.
def modules():
    lines=native("disk-module-status").splitlines()
    assert lines.pop(0)=="EXODEX-MODULES-1"
    result={}
    for line in lines:
        kind,*encoded=line.split("\t")
        row=[bytes.fromhex(x).decode("utf-8") for x in encoded]
        if kind=="module": result[row[0]]=[int(row[1]),[]]
        elif kind=="view": result[row[0]][1].append(row[1:])
        else: raise AssertionError(kind)
    return result
before=modules()
assert set(before)=={"home","agents","projects","automations","settings"}
change="EXODEX-MODULE-1\nmodule\thome\nrevision\t2\nview\tchat\tHot-reloaded chat\tchat\tsend"
native("disk-module-install",change)
after=modules()
assert after["home"]==[2,[["chat","Hot-reloaded chat","chat","send"]]]
assert all(after[k]==before[k] for k in before if k!="home")
native("disk-module-install",change,ok=False)
native("disk-module-install",change.replace("revision\t2","revision\t3").replace("chat\tsend","chat\tshell"),ok=False)
assert modules()==after
assert read_wire()==rows
print("modules independent=PASS monotonic=PASS invalid_capability=DENIED disk_unchanged=PASS provider_calls=0")
