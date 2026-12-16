#!/usr/bin/env bash
# web_fetch — params JSON on stdin, embedded python3 extractor.
set -euo pipefail
PARAMS=$(cat || true)
export PARAMS
python3 - <<PYEOF
import json,sys,re,html as H,urllib.request,urllib.error
raw=__import__('os').environ.get('PARAMS','')
try: d=json.loads(raw or "{}")
except Exception: d={}
url=str(d.get("url","")).strip()
def out(ok,txt,err=None):
    print(json.dumps({"success":ok,"url":url,"output":txt,"error":err},ensure_ascii=False))
if not (url.startswith("http://") or url.startswith("https://")):
    out(False,"","http/https URL required"); sys.exit(0)
req=urllib.request.Request(url,headers={"User-Agent":"Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36"})
try:
    s=urllib.request.urlopen(req,timeout=30).read().decode("utf-8","replace")
except urllib.error.HTTPError as e:
    out(False,"","HTTP "+str(e.code)+" for "+url); sys.exit(0)
except Exception as e:
    out(False,"","fetch failed: "+str(e)[:200]); sys.exit(0)
s=re.sub(r"(?is)<(script|style|nav|footer|header).*?</\1>"," ",s)
text=re.sub(r"(?s)<[^>]+>"," ",s)
text=H.unescape(text)
text=re.sub(r"\s+"," ",text).strip()[:12000]
out(True,text)
PYEOF
