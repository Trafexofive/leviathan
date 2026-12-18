#!/usr/bin/env bash
# web_search — Brave API primary (key from env or shell secrets), DDG fallback.
# Params JSON on stdin. All logic in the embedded python3 for portability.
set -euo pipefail
PARAMS=$(cat || true)
export PARAMS
python3 - <<PYEOF
import json,sys,urllib.parse,os
raw=__import__('os').environ.get('PARAMS','')
try: d=json.loads(raw or "{}")
except Exception: d={}
query=str(d.get("query","")).strip()
count=int(d.get("count",8) or 8)
count=max(1,min(count,20))
if not query:
    print(json.dumps({"success":False,"error":"query required"})); sys.exit(0)
key=os.environ.get("BRAVE_API_KEY","")
if not key:
    for rel in [".config/zsh/secrets.zsh",".zshenv",".config/zsh/.zshenv"]:
        try:
            t=open(os.path.expanduser("~")+"/"+rel,encoding="utf-8",errors="replace").read()
            import re
            m=re.search(r"BRAVE_API_KEY\s*=\s*\"?([^\"\s]+)\"?",t)
            if m: key=m.group(1); break
        except Exception: pass
def out(engine,lines,err=None):
    print(json.dumps({"success":err is None,"engine":engine,"output":"\n".join(lines),"error":err},ensure_ascii=False))
if key:
    import urllib.request
    url="https://api.search.brave.com/res/v1/web/search?q="+urllib.parse.quote(query)+"&count="+str(count)
    req=urllib.request.Request(url,headers={"X-Subscription-Token":key,"Accept":"application/json"})
    try:
        data=json.load(urllib.request.urlopen(req,timeout=20))
        lines=[]
        for r in data.get("web",{}).get("results",[])[:count]:
            lines.append(str(r.get("title",""))+" | "+str(r.get("url",""))+" | "+str(r.get("description",""))[:200])
        out("brave",lines)
        sys.exit(0)
    except Exception:
        # Brave failed (quota/402/network) — fall through to DDG instead of dying.
        pass
import urllib.request,re
enc=urllib.parse.quote_plus(query)
req=urllib.request.Request("https://html.duckduckgo.com/html/",data=("q="+enc).encode(),headers={"User-Agent":"Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36","Content-Type":"application/x-www-form-urlencoded"})
try:
    s=urllib.request.urlopen(req,timeout=20).read().decode("utf-8","replace")
except Exception as e:
    out("duckduckgo",[],"ddg fetch failed: "+str(e)[:200]); sys.exit(0)
lines=[]
for m in re.finditer(r'class="result__a" href="([^"]+)"[^>]*>(.*?)</a>',s,re.S):
    u=m.group(1); t=re.sub(r"<[^>]+>","",m.group(2)).strip()
    mm=re.search(r"uddg=([^&]+)",u)
    if mm: u=urllib.parse.unquote(mm.group(1))
    if u.startswith("http") and t: lines.append(t+" | "+u)
    if len(lines)>=count: break
out("duckduckgo",lines,None if lines else "no results (possible CAPTCHA/rate-limit)")
PYEOF
