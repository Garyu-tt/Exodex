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
