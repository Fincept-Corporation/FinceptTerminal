"""collect_texts.py — refresh the two lists of English texts that tr() cannot see.

    python .github/scripts/i18n/collect_texts.py            (from anywhere; writes the two files below)

src/core/i18n/MessageTexts.cpp   sentences of services, brokers and data scripts (errors, reasons, notes). The
                                 widgets translate them when they show them: i18n::message_text().
src/core/i18n/CatalogTexts.cpp   titles, descriptions and hints of resources/component_catalog.json and
                                 resources/data_connectors.json: i18n::catalog_text().

New entries then need a translation in translations/*.ts (contexts MessageTexts and CatalogTexts). Extract all open
texts with Qt's lupdate over a list of the source files; leave src/services/news/RssFeedProbeService.cpp out of it,
lupdate never comes back from that file.
"""
import ast
import json
import os
import re

R = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../fincept-qt")).replace("\\", "/") + "/"

SKIP=re.compile(r"selftest|/migrations/|/sqlite/|/logging/|/theme/|core/i18n/|LlmPrompts|Prompt|/mcp/|telemetry|FinceptDocs|strategy|Harness.*Prompt|core/actions",re.I)
CALL=re.compile(r"(\btr|translate|\w*_tr|\w*Tr|LOG_\w+|\w*audit\w*|logf|\w*NOOP|qDebug|qWarning|setObjectName|setStyleSheet|setProperty|prepare|exec|execute|execute_batch|QRegularExpression|fromJson|contains|startsWith|endsWith|indexOf|check|QVERIFY2?|agent_note|append_line)\s*\($")
def literals(s):
    """(start, text, enclosing call names, tail) of each run of adjacent string literals"""
    i=0;n=len(s);stack=[];out=[]
    while i<n:
        c=s[i]
        if s.startswith("//",i): i=s.find("\n",i); i=n if i<0 else i; continue
        if s.startswith("/*",i): i=s.find("*/",i)+2; continue
        if c=="'" and i+2<n:
            j=i+1
            while j<n and s[j]!="'": j+=2 if s[j]=="\\" else 1
            i=j+1; continue
        if s.startswith('R"',i):
            m=re.match(r'R"([^(\s]*)\(',s[i:])
            if m: i=s.find(")"+m.group(1)+'"',i)+len(m.group(1))+2; continue
        if c=='"':
            st=i;t=""
            while True:
                j=i+1
                while j<n and s[j]!='"': j+=2 if s[j]=="\\" else 1
                t+=s[i+1:j]; k=j+1
                m=re.match(r"\s*\"",s[k:])
                if m: i=k+m.end()-1; continue
                break
            out.append((st,t,list(stack),s[k:k+60],s[max(0,st-60):st])); i=k; continue
        if c=="(": stack.append(re.search(r"[\w:]*\s*$",s[max(0,i-50):i]).group(0).strip()+"(")
        elif c==")" and stack: stack.pop()
        elif c in ";{}" : stack=[] if c==";" else stack
        i+=1
    return out
def unesc(t):
    t=re.sub(r"\\x([0-9A-Fa-f]{2})",lambda m:chr(int(m.group(1),16)),t)
    try: t=t.encode("latin-1").decode("utf-8") if re.search("[\x80-\xff]",t) and all(ord(c)<256 for c in t) else t
    except UnicodeError: pass
    return t.replace('\\"','"').replace("\\n","\n").replace("\\\\","\\").replace("\\t"," ")
SENT=re.compile(r"^[A-Z%][^\n]*[a-z]{2,}[^\n]* [^\n]*[a-z]{2,}")
BAD=re.compile(r"SELECT |INSERT |UPDATE |CREATE |DELETE |https?://\S+$|[{}]|\bcolor:|font-|<\w+|^\s*You are |```|^Fincept/|Content-Type|\\u|::|->|\$\{|--[a-z]")
M={}
def add(t,src):
    t=t.strip()
    if len(t)<12 or len(t)>420 or len(t.split())<3 or not SENT.search(t) or BAD.search(t): return
    M.setdefault(t,src)
for top in ("services","trading","auth","network","storage","python","core","algo_engine"):
    for d,_,fs in os.walk(R+"src/"+top):
        for f in sorted(fs):
            p=(d+"/"+f).replace("\\","/")
            if not f.endswith((".cpp",".h")) or SKIP.search(p): continue
            s=open(p,encoding="utf-8",errors="replace").read()
            for st,t,calls,tail,before in literals(s):
                if any(CALL.search(c) for c in calls): continue
                line=s[s.rfind("\n",0,st)+1:st]
                stmt=s[max(s.rfind(";",0,st),s.rfind("{",0,st),s.rfind("}",0,st))+1:st]
                if not re.search(r"err|Err|fail|message|reason|return|why|note|status|refus|problem|missing|\?|:|emit|cb\(|text",stmt): continue
                t=unesc(t)
                if re.match(r"\s*\)?\s*\+",tail) or t.endswith(" "): t=t.rstrip()+" %1" if "%1" not in t else t
                add(t,p[len(R):])
nc=len(M)
PY=["scripts/country_macro.py","scripts/exchange_listings.py","scripts/exchange_filings.py","scripts/derivatives/exchange_options.py","scripts/derivatives/deriv_market.py","scripts/local_prices.py","scripts/source_terms.py","scripts/yfinance_data.py","scripts/fincept_yahoo.py","scripts/fincept_connector.py","scripts/screener_data.py","scripts/equity_research_data.py","scripts/Analytics/backtesting/base/price_store.py","scripts/macro_data.py","scripts/news_data.py"]
for p in PY:
    if not os.path.exists(R+p): continue
    tree=ast.parse(open(R+p,encoding="utf-8").read()); docs=set()
    for n in ast.walk(tree):
        if isinstance(n,(ast.Module,ast.FunctionDef,ast.ClassDef)) and n.body and isinstance(n.body[0],ast.Expr) and isinstance(getattr(n.body[0],"value",None),ast.Constant): docs.add(id(n.body[0].value))
        if isinstance(n,ast.Call) and getattr(n.func,"attr",getattr(n.func,"id","")) in ("_log","add_argument","compile","ArgumentParser","add_parser","print"): 
            for x in ast.walk(n): docs.add(id(x))
    inner=set()
    for n in ast.walk(tree):
        if isinstance(n,ast.JoinedStr):
            for x in n.values: inner.add(id(x))
            if id(n) in docs: continue
            k=0;t=""
            for x in n.values:
                if isinstance(x,ast.Constant): t+=str(x.value)
                else: k+=1; t+="%%%d"%k
            add(t,p)
    for n in ast.walk(tree):
        if isinstance(n,ast.Constant) and isinstance(n.value,str) and id(n) not in docs and id(n) not in inner:
            t=n.value; k=[0]
            if "{}" in t: 
                while "{}" in t: k[0]+=1; t=t.replace("{}","%%%d"%k[0],1)
            add(t,p)

DROP=re.compile(r"^WARNING|^CALL |LlmToolGate|YIELD|was not run\. Answer|^Tool |without tools|^USER|\bstderr=|symbol=%|^SOURCE:|^HTTP/|^Mozilla|^Bearer|^Set-|^%\d+$|\.py\b.*usage|^usage|\t|^[MdyHhmsz ,:AP/.-]+$|\(\?|\\\\s|\\s\*|\[\^|\bFROM \w+ |\bWHERE \w|\bVALUES\b|^HTTP.*(Client|Server) Error:|\bPRIMARY KEY\b|^You can |^Each of ")
FILES=re.compile(r"LlmToolGate|LlmToolLoop|AgentStreamParsers.*Prompt|FiledFacts.*prompt",re.I)
FIRST = "The source did not answer. Try again in a moment."  # message_text() looks at this one: keep it translated


def quoted(text, indent):
    lines, cur = [], ""
    for part in re.findall(r"\S+\s*", text) or [text]:
        if len(cur) + len(part) > 98 and cur:
            lines.append(cur)
            cur = ""
        cur += part
    lines.append(cur)
    return ("\n" + indent).join(json.dumps(line, ensure_ascii=False) for line in lines)


def put(path, name, context, texts):
    """Replaces the entries of the list `name` in a source file; its line ends stay."""
    raw = open(R + path, "rb").read()
    eol = "\r\n" if b"\r\n" in raw else "\n"
    code = raw.decode("utf-8").replace("\r\n", "\n")
    start = code.index(name + "[] = {\n") + len(name + "[] = {\n")
    end = code.index("\n};", start)
    rows = []
    for t in texts:
        rows.append('    QT_TRANSLATE_NOOP("%s", %s),' % (context, quoted(t, "    ")) if len(t) < 78 else
                    '    QT_TRANSLATE_NOOP("%s",\n                      %s),' % (context, quoted(t, " " * 22)))
    code = code[:start] + "\n".join(rows) + code[end:]
    open(R + path, "wb").write(code.replace("\n", eol).encode("utf-8"))
    print(path, len(texts), "texts")


messages = [t for t, f in M.items() if not DROP.search(t) and not FILES.search(f) and len(re.sub(r"%\d+", "", t).strip()) >= 10]
put("src/core/i18n/MessageTexts.cpp", "kMessageTextList", "MessageTexts", [FIRST] + [t for t in messages if t != FIRST])

components = json.load(open(R + "resources/component_catalog.json", encoding="utf-8"))["components"]
connectors = json.load(open(R + "resources/data_connectors.json", encoding="utf-8"))["connectors"]
catalog = []
for item, keys in [(c, ("category", "title", "description")) for c in components] + \
                  [(c, ("category", "region", "desc", "broken", "key_note")) for c in connectors] + \
                  [(p, ("help",)) for c in connectors for m in c["commands"] for p in m.get("params") or []]:
    for key in keys:
        text = (item.get(key) or "").strip()
        if len(text) > 2 and text not in catalog:
            catalog.append(text)
put("src/core/i18n/CatalogTexts.cpp", "kCatalogTextList", "CatalogTexts", catalog)
