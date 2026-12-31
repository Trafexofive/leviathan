"""Race tasks. Each builds a workspace from a seed-free generator and is judged
by code outside that workspace, so an agent cannot pass by editing the check.

A task is (prompt, build(dir), judge(dir) -> str). judge returns "" on success,
otherwise the reason. Two tasks (trail, facts) reward remembering earlier
output, which is what an append-only context is good at.
"""
from __future__ import annotations

import json
import random
import subprocess
import sys
from pathlib import Path

CHECK_RULE = "Do not edit check.py. You are done when `python3 check.py` prints ALL CHECKS PASSED."


def put(root: Path, name: str, text: str) -> None:
    p = root / name
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text)


def run_check(root: Path, source: str) -> str:
    put(root, "check.py", source)  # restore the original before judging
    try:
        r = subprocess.run([sys.executable, "check.py"], cwd=root, capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return "check timed out"
    out = r.stdout + r.stderr
    return "" if r.returncode == 0 and "ALL CHECKS PASSED" in out else out.strip()[-200:] or "check failed"


# Every check prints what passed too, like a normal verbose test run.
RUNNER = '''

def main():
    failed = 0
    for name, fn in sorted(globals().items()):
        if not name.startswith("test_"):
            continue
        try:
            fn()
        except Exception as e:
            failed += 1
            print(f"FAIL {name}")
            traceback.print_exc(limit=-2, file=sys.stdout)
            if STOP_AT_FIRST:
                break
        else:
            print(f"ok   {name} ........................................ {fn.__doc__ or ''}")
    if failed:
        print(f"{failed} failed")
        sys.exit(1)
    print("ALL CHECKS PASSED")


main()
'''
HEAD = "import sys, traceback\nSTOP_AT_FIRST = %s\n"

# ── bugs: four modules, one planted bug each ───────────────────────────────

PRICING = '''"""Prices, discounts and tax."""

TAX = {"MA": 0.20, "FR": 0.20, "DE": 0.19, "US": 0.0}


def subtotal(lines):
    """Sum of qty * unit price over (sku, qty, unit) lines."""
    total = 0.0
    for sku, qty, unit in lines:
        if qty < 0:
            raise ValueError(f"negative quantity for {sku}")
        total += qty * unit
    return round(total, 2)


def volume_discount(amount):
    """5% from 100, 10% from 500, 15% from 1000. The limit itself counts."""
    if amount > 1000:
        return 0.15
    if amount >= 500:
        return 0.10
    if amount >= 100:
        return 0.05
    return 0.0


def with_tax(amount, country):
    if country not in TAX:
        raise KeyError(f"no tax rate for {country}")
    return round(amount * (1 + TAX[country]), 2)


def invoice_total(lines, country):
    base = subtotal(lines)
    base = round(base * (1 - volume_discount(base)), 2)
    return with_tax(base, country)


def format_money(amount, currency="EUR"):
    """1234.5 -> '1,234.50 EUR'"""
    return f"{amount:,.2f} {currency}"
'''
STOCK = '''"""Stock levels by warehouse."""


class Stock:
    def __init__(self):
        self.levels = {}

    def receive(self, warehouse, sku, qty):
        if qty <= 0:
            raise ValueError("qty must be positive")
        key = (warehouse, sku)
        self.levels[key] = self.levels.get(key, 0) + qty

    def available(self, sku):
        """Total over all warehouses."""
        return sum(q for (w, s), q in self.levels.items() if s == sku)

    def reserve(self, sku, qty):
        """Take qty from the fullest warehouses first. All or nothing."""
        if self.available(sku) < qty:
            return None
        taken = []
        rows = sorted(((q, w) for (w, s), q in self.levels.items() if s == sku))
        for q, w in rows:
            if qty == 0:
                break
            n = min(q, qty)
            if n == 0:
                continue
            self.levels[(w, sku)] -= n
            taken.append((w, n))
            qty -= n
        return taken

    def low(self, limit):
        """SKUs whose total is under limit, sorted."""
        skus = {s for (_, s) in self.levels}
        return sorted(s for s in skus if self.available(s) < limit)
'''
CART = '''"""A customer's cart."""
from pricing import invoice_total


class Cart:
    def __init__(self, country, lines=[]):
        self.country = country
        self.lines = lines

    def add(self, sku, qty, unit):
        for i, (s, q, u) in enumerate(self.lines):
            if s == sku and u == unit:
                self.lines[i] = (s, q + qty, u)
                return
        self.lines.append((sku, qty, unit))

    def remove(self, sku):
        self.lines = [l for l in self.lines if l[0] != sku]

    def count(self):
        return sum(q for _, q, _ in self.lines)

    def total(self):
        return invoice_total(self.lines, self.country)

    def merge(self, other):
        for sku, qty, unit in other.lines:
            self.add(sku, qty, unit)
'''
REPORT = '''"""Text reports."""
from pricing import format_money


def top_sellers(sales, n):
    """sales: (sku, qty). Most sold first, ties by name."""
    totals = {}
    for sku, qty in sales:
        totals[sku] = totals.get(sku, 0) + qty
    return sorted(totals.items(), key=lambda kv: (kv[1], kv[0]), reverse=True)[:n]


def table(rows, headers):
    widths = [max(len(str(r[i])) for r in [headers] + rows) for i in range(len(headers))]
    out = []
    for r in [headers] + rows:
        out.append(" | ".join(str(c).ljust(w) for c, w in zip(r, widths)).rstrip())
    out.insert(1, "-+-".join("-" * w for w in widths))
    return "\\n".join(out)


def daily(day, sales, revenue):
    head = f"{day}: {format_money(revenue)}"
    return head + "\\n" + table([list(x) for x in top_sellers(sales, 3)], ["sku", "sold"])
'''
BUGS_CHECK = HEAD % "False" + '''
import pricing, stock, cart, report

def test_01_subtotal():
    """adds lines"""
    assert pricing.subtotal([("a", 2, 1.5), ("b", 1, 4)]) == 7.0
def test_02_discount_small():
    """under and at 100"""
    assert pricing.volume_discount(99) == 0 and pricing.volume_discount(100) == 0.05
def test_03_discount_edges():
    """the limit itself counts"""
    assert pricing.volume_discount(500) == 0.10
    assert pricing.volume_discount(1000) == 0.15, "1000 should give 15%"
def test_04_invoice():
    """discount then tax"""
    assert pricing.invoice_total([("a", 10, 100)], "DE") == 1011.5
def test_05_money():
    """thousands separator"""
    assert pricing.format_money(1234.5) == "1,234.50 EUR"
def test_06_reserve_fullest():
    """fullest warehouse first"""
    s = stock.Stock(); s.receive("casa", "x", 3); s.receive("rabat", "x", 9); s.receive("fes", "x", 5)
    assert s.reserve("x", 11) == [("rabat", 9), ("fes", 2)]
def test_07_reserve_all_or_nothing():
    """refuses and leaves stock alone"""
    s = stock.Stock(); s.receive("casa", "x", 3)
    assert s.reserve("x", 4) is None and s.available("x") == 3
def test_08_low():
    """sorted"""
    s = stock.Stock(); s.receive("casa", "b", 1); s.receive("casa", "a", 1); s.receive("casa", "c", 9)
    assert s.low(5) == ["a", "b"]
def test_09_carts_are_separate():
    """two carts share nothing"""
    a = cart.Cart("FR"); a.add("x", 1, 10.0); b = cart.Cart("FR")
    assert b.count() == 0, f"a new cart already holds {b.lines}"
def test_10_cart_total():
    """through pricing"""
    a = cart.Cart("FR"); a.add("x", 1, 10.0); a.add("x", 2, 10.0)
    assert a.count() == 3 and a.total() == 36.0
def test_11_top():
    """ties by name, a before b"""
    assert report.top_sellers([("b", 2), ("a", 2), ("c", 5)], 3) == [("c", 5), ("a", 2), ("b", 2)]
def test_12_daily():
    """whole report"""
    assert report.daily("Mon", [("a", 1)], 12) == "Mon: 12.00 EUR\\nsku | sold\\n----+-----\\na   | 1"
''' + RUNNER


def bugs_build(root):
    for n, s in (("pricing.py", PRICING), ("stock.py", STOCK), ("cart.py", CART), ("report.py", REPORT)):
        put(root, n, s)
    put(root, "check.py", BUGS_CHECK)


# ── spec: write a module from a document, one failing check at a time ──────

SPEC = """# duration.py

Write a module `duration.py` with two functions.

## parse(text) -> int

Turns a duration into whole seconds.

1. Units: `d` (86400), `h` (3600), `m` (60), `s` (1). `parse("1h30m")` is 5400.
2. Spaces between parts are allowed: `parse("1h 30m")`.
3. A bare number means seconds: `parse("45")` is 45.
4. Upper case works too: `parse("2H")`.
5. A leading `-` negates the whole value: `parse("-1m30s")` is -90.
6. Decimals are allowed in the last part only: `parse("1.5h")` is 5400, `parse("1h1.5m")` is 3690.
   `parse("1.5h10m")` raises ValueError.
7. Units must go from large to small and appear once. `parse("5m1h")` and `parse("1h2h")` raise ValueError.
8. An empty or unknown text raises ValueError, and the message contains the text.
9. `parse("01:30")` is 90 and `parse("01:30:05")` is 5405. Minutes and seconds in this form must be under 60.

## show(seconds) -> str

1. `show(5400)` is `1h30m`. Units that are zero are left out.
2. `show(0)` is `0s`.
3. `show(-90)` is `-1m30s`.
4. Days are used: `show(90061)` is `1d1h1m1s`.
"""
SPEC_CHECK = HEAD % "True" + '''
import duration as d

def raises(text):
    try:
        d.parse(text)
    except ValueError as e:
        return str(e)
    raise AssertionError(f"parse({text!r}) should raise ValueError")
def test_01_basic():
    assert d.parse("1h30m") == 5400
def test_02_spaces():
    assert d.parse("1h 30m") == 5400
def test_03_bare():
    assert d.parse("45") == 45
def test_04_upper():
    assert d.parse("2H") == 7200
def test_05_negative():
    assert d.parse("-1m30s") == -90
def test_06_decimal():
    assert d.parse("1.5h") == 5400 and d.parse("1h1.5m") == 3690
def test_07_decimal_only_last():
    raises("1.5h10m")
def test_08_order():
    raises("5m1h"); raises("1h2h")
def test_09_unknown():
    assert "3 parsecs" in raises("3 parsecs"); raises("")
def test_10_clock():
    assert d.parse("01:30") == 90 and d.parse("01:30:05") == 5405
def test_11_clock_range():
    raises("01:75"); raises("01:60:05")
def test_12_show():
    assert d.show(5400) == "1h30m" and d.show(0) == "0s"
def test_13_show_negative():
    assert d.show(-90) == "-1m30s"
def test_14_show_days():
    assert d.show(90061) == "1d1h1m1s"
def test_15_int():
    assert isinstance(d.parse("1.5h"), int) and isinstance(d.parse("45"), int)
''' + RUNNER


def spec_build(root):
    put(root, "SPEC.md", SPEC)
    put(root, "check.py", SPEC_CHECK)


# ── rename: one name in nine files, with a look-alike that must stay ───────

def rename_build(root):
    names = ["orders", "users", "stock", "refunds", "coupons", "audit", "export", "alerts"]
    put(root, "store/__init__.py", "")
    put(root, "store/db.py", '"""Tiny in-memory store."""\n\nDATA = {}\n\n\n'
        'def fetch_rows(table, limit=100):\n    """Rows of a table, oldest first."""\n    return list(DATA.get(table, []))[:limit]\n\n\n'
        'def fetch_rows_cached(table):\n    """Kept for the mobile app, which imports it by name."""\n    return tuple(fetch_rows(table))\n\n\n'
        'def insert(table, row):\n    DATA.setdefault(table, []).append(row)\n')
    for i, n in enumerate(names):
        style = i % 3
        imp = ("from store.db import fetch_rows, insert\n" if style == 0 else
               "from store import db\n" if style == 1 else "from store.db import fetch_rows as rows, fetch_rows_cached, insert\n")
        call = "fetch_rows" if style == 0 else "db.fetch_rows" if style == 1 else "rows"
        ins = "db.insert" if style == 1 else "insert"
        extra = f'\n\ndef quick():\n    return len(fetch_rows_cached("{n}"))\n' if style == 2 else ""
        put(root, f"store/{n}.py", f'"""{n.title()}: thin layer over db.fetch_rows."""\n{imp}\n\n'
            f'def add(**row):\n    {ins}("{n}", row)\n    return row\n\n\n'
            f'def recent(limit=10):\n    return {call}("{n}", limit)\n\n\n'
            f'def find(key, value):\n    return [r for r in {call}("{n}") if r.get(key) == value]\n{extra}')
    put(root, "README.md", "# store\n\nRead rows with `fetch_rows(table)`; the mobile app uses `fetch_rows_cached`.\n")
    put(root, "check.py", rename_check(names))


def rename_check(names):
    return HEAD % "False" + f'''
import importlib, re, pathlib
NAMES = {names!r}
def files():
    return [p for p in list(pathlib.Path("store").glob("*.py")) + [pathlib.Path("README.md")]]
def test_1_old_name_gone():
    left = [str(p) for p in files() if re.search(r"\\bfetch_rows\\b", p.read_text())]
    assert not left, f"fetch_rows still in {{left}}"
def test_2_new_name():
    from store import db
    assert callable(db.load_rows)
def test_3_cached_name_stays():
    from store import db
    db.insert("t", 1)
    assert db.fetch_rows_cached("t") == (1,), "fetch_rows_cached must keep its name"
def test_4_modules_work():
    for n in NAMES:
        m = importlib.import_module("store." + n)
        m.add(id=1); m.add(id=2)
        assert m.recent(1) == [{{"id": 1}}] and m.find("id", 2) == [{{"id": 2}}], n
''' + RUNNER


# ── edits: ten changes to one 250-line file, so line numbers keep moving ───

RULES = [("retry_count", 3, 5), ("timeout_ms", 1500, 4000), ("page_size", 50, 200), ("max_upload_mb", 10, 64),
         ("session_hours", 12, 8), ("log_level", "info", "warning"), ("cache_ttl", 60, 300), ("workers", 2, 6),
         ("queue_name", "default", "priority"), ("backoff", 1.5, 2.0)]
FILLER = ["region", "bucket", "prefix", "locale", "theme", "currency", "webhook", "digest", "mirror", "quota",
          "window", "shard"]


def edits_source():
    rng = random.Random(7)
    out = ['"""Settings. One function per setting so callers can patch them."""', "import os", ""]
    items = [(n, old) for n, old, _ in RULES] + [(n, i) for i, n in enumerate(FILLER)]
    rng.shuffle(items)
    for n, v in items:
        out += ["", f"def {n}(env=None):", f'    """Value of {n.replace("_", " ")}."""', "    env = env or os.environ",
                f'    raw = env.get("APP_{n.upper()}")', "    if raw is None:", f"        return {v!r}",
                f"    return type({v!r})(raw)", ""]
    return "\n".join(out)


def edits_build(root):
    put(root, "settings.py", edits_source())
    todo = ["# Changes for this release", ""]
    for i, (n, _, new) in enumerate(RULES, 1):
        todo.append(f"{i}. `{n}`: the default becomes `{new!r}`.")
    todo += ["11. Add a function `all_settings(env=None)` at the end that returns a dict with every setting's name and value.",
             "12. An empty string in the environment counts as not set, for `workers` and `cache_ttl`.", "",
             "Everything else stays as it is."]
    put(root, "TODO.md", "\n".join(todo) + "\n")
    put(root, "check.py", EDITS_CHECK)


EDITS_CHECK = HEAD % "False" + f'''
import settings
NEW = {{{", ".join(f"{n!r}: {new!r}" for n, _, new in RULES)}}}
SAME = {{{", ".join(f"{n!r}: {i!r}" for i, n in enumerate(FILLER))}}}
def test_1_defaults():
    wrong = {{k: getattr(settings, k)({{"x": "1"}}) for k, v in NEW.items() if getattr(settings, k)({{"x": "1"}}) != v}}
    assert not wrong, f"wrong defaults: {{wrong}}"
def test_2_others_untouched():
    for k, v in SAME.items():
        assert getattr(settings, k)({{"x": "1"}}) == v, k
def test_3_env_still_works():
    assert settings.page_size({{"APP_PAGE_SIZE": "7"}}) == 7 and settings.backoff({{"APP_BACKOFF": "3"}}) == 3.0
def test_4_empty_env():
    assert settings.workers({{"APP_WORKERS": ""}}) == 6 and settings.cache_ttl({{"APP_CACHE_TTL": ""}}) == 300
def test_5_all_settings():
    got = settings.all_settings({{"x": "1"}})
    assert got == {{**NEW, **SAME}}, f"all_settings gives {{got}}"
''' + RUNNER


# ── logs: answers buried in 1,500 lines ────────────────────────────────────

def logs_data():
    rng = random.Random(11)
    services = ["api", "auth", "billing", "mailer"]
    files, rows = {}, []
    for f in range(3):
        lines = []
        for i in range(500):
            svc = rng.choice(services)
            lvl = rng.choices(["INFO", "WARN", "ERROR"], [90, 7, 3])[0]
            ms = rng.randint(3, 900)
            rid = f"{rng.randrange(16**6):06x}"
            ts = f"2026-12-{10 + f:02d}T{i // 60:02d}:{i % 60:02d}:00"
            rows.append((ts, lvl, svc, rid, ms))
            lines.append(f"{ts} {lvl:<5} {svc} req={rid} took={ms}ms msg=\"{rng.choice(['ok', 'cache miss', 'slow query', 'upstream reset', 'retrying'])}\"")
        files[f"logs/app-{f + 1}.log"] = "\n".join(lines) + "\n"
    errs = [r for r in rows if r[1] == "ERROR"]
    slow = max(rows, key=lambda r: r[4])
    want = {"errors_by_service": {s: sum(r[2] == s for r in errs) for s in services},
            "slowest_request": next(r[3] for r in rows if r[4] == slow[4]),
            "first_billing_error": next(r[0] for r in errs if r[2] == "billing"),
            "total_lines": len(rows)}
    return files, want


def logs_build(root):
    for n, t in logs_data()[0].items():
        put(root, n, t)


def read_json(root, name):
    try:
        return json.loads((root / name).read_text()), ""
    except (OSError, ValueError) as e:
        return None, f"{name}: {e}"


def logs_judge(root):
    got, err = read_json(root, "answer.json")
    want = logs_data()[1]
    if err:
        return err
    return "" if got == want else f"want {want} got {str(got)[:200]}"


# ── trail: eight documents in a chain, each holding one piece ──────────────

WORDS = "harbor signal copper meadow lantern orbit velvet thunder cobalt willow ember quartz ripple saddle".split()


def trail_data():
    rng = random.Random(23)
    stops = [f"{rng.randrange(16**4):04x}" for _ in range(8)]
    pieces = [f"{rng.choice(WORDS)}{rng.randint(10, 99)}" for _ in stops]
    files = {}
    for i, s in enumerate(stops):
        para = [" ".join(rng.choice(WORDS) for _ in range(14)).capitalize() + "." for _ in range(22)]
        para.insert(rng.randrange(4, 20), f"The piece kept here is {pieces[i]}.")
        para.append(f"Continue with archive/{stops[i + 1]}.txt." if i + 1 < len(stops) else "This is the last document.")
        files[f"archive/{s}.txt"] = f"Document {s}\n\n" + "\n".join(para) + "\n"
    for _ in range(12):  # documents off the trail
        s = f"{rng.randrange(16**4):04x}"
        files.setdefault(f"archive/{s}.txt", f"Document {s}\n\n" + "\n".join(
            [" ".join(rng.choice(WORDS) for _ in range(14)).capitalize() + "." for _ in range(20)]
            + [f"The piece kept here is {rng.choice(WORDS)}{rng.randint(10, 99)}.", "This document is not on the trail."]) + "\n")
    return stops[0], pieces, files


def trail_build(root):
    for n, t in trail_data()[2].items():
        put(root, n, t)


def trail_judge(root):
    want = "-".join(trail_data()[1])
    p = root / "answer.txt"
    got = p.read_text().strip() if p.exists() else "(no answer.txt)"
    return "" if got == want else f"want {want} got {got[:120]}"


# ── facts: ten service sheets into one table ───────────────────────────────

def facts_data():
    rng = random.Random(31)
    names = ["atlas", "beacon", "cinder", "delta", "echo", "fathom", "glacier", "helix", "indigo", "juniper"]
    want, files = {}, {}
    for n in names:
        owner = rng.choice(["Salma", "Youssef", "Ines", "Karim", "Nadia", "Omar"])
        port, ver, dep = rng.randint(3000, 9999), f"{rng.randint(1, 9)}.{rng.randint(0, 20)}.{rng.randint(0, 9)}", rng.choice(names)
        want[n] = {"owner": owner, "port": port, "version": ver, "depends_on": dep}
        old = rng.randint(3000, 9999)
        prose = lambda k: "\n".join(" ".join(rng.choice(WORDS) for _ in range(15)).capitalize() + "." for _ in range(k))
        files[f"services/{n}.md"] = (
            f"# {n}\n\n{prose(8)}\n\n## History\n\nIt used to listen on port {old}. {prose(4)}\n\n"
            f"## Today\n\n{owner} looks after {n}. {prose(3)}\nThe service listens on port {port} and runs version {ver}.\n"
            f"{prose(5)}\nWhen {dep} is down, {n} stops too, because it depends on it.\n\n{prose(6)}\n")
    return want, files


def facts_build(root):
    for n, t in facts_data()[1].items():
        put(root, n, t)


def facts_judge(root):
    got, err = read_json(root, "services.json")
    want = facts_data()[0]
    if err:
        return err
    if not isinstance(got, dict):
        return "services.json is not an object"
    bad = [n for n in want if got.get(n) != want[n]]
    return "" if not bad and len(got) == len(want) else f"wrong or missing: {bad}"


# ── signature: a parameter threaded through five modules ───────────────────

def signature_build(root):
    put(root, "fx.py", '"""Exchange rates to EUR."""\nRATES = {"EUR": 1.0, "USD": 0.9, "MAD": 0.09}\n\n\n'
        'def to_eur(amount, currency):\n    return round(amount * RATES[currency], 2)\n')
    put(root, "ledger.py", '"""Entries, all in EUR so far."""\n\nENTRIES = []\n\n\n'
        'def post(account, amount):\n    ENTRIES.append({"account": account, "amount": amount})\n    return len(ENTRIES)\n\n\n'
        'def balance(account):\n    return round(sum(e["amount"] for e in ENTRIES if e["account"] == account), 2)\n\n\n'
        'def reset():\n    ENTRIES.clear()\n')
    put(root, "wallet.py", '"""A wallet posts to the ledger."""\nimport ledger\n\n\nclass Wallet:\n    def __init__(self, owner):\n        self.owner = owner\n\n'
        '    def deposit(self, amount):\n        if amount <= 0:\n            raise ValueError("amount must be positive")\n        return ledger.post(self.owner, amount)\n\n'
        '    def withdraw(self, amount):\n        if amount > self.balance():\n            raise ValueError("not enough money")\n        return ledger.post(self.owner, -amount)\n\n'
        '    def balance(self):\n        return ledger.balance(self.owner)\n')
    put(root, "transfer.py", '"""Move money between wallets."""\n\n\ndef transfer(src, dst, amount):\n    src.withdraw(amount)\n    dst.deposit(amount)\n    return amount\n\n\n'
        'def split(src, dsts, amount):\n    share = round(amount / len(dsts), 2)\n    for d in dsts:\n        transfer(src, d, share)\n    return share\n')
    put(root, "payroll.py", '"""Pay a list of people."""\nfrom transfer import transfer\n\n\ndef pay(company, people):\n    """people: (wallet, amount)"""\n    done = []\n    for wallet, amount in people:\n        transfer(company, wallet, amount)\n        done.append(wallet.owner)\n    return done\n')
    put(root, "TASK.md", "# Add currencies\n\nEvery function that takes an amount gets a last parameter `currency=\"EUR\"`:\n"
        "`ledger.post`, `Wallet.deposit`, `Wallet.withdraw`, `transfer` and `split`.\n\n"
        "- The ledger keeps amounts in EUR: convert once, with `fx.to_eur`, in `ledger.post`.\n"
        "- Each entry also keeps the original: keys `original` (the amount as given) and `currency`.\n"
        "- `withdraw` compares the EUR value with the balance.\n"
        "- `payroll.pay` accepts people as (wallet, amount) or (wallet, amount, currency).\n"
        "- An unknown currency raises ValueError with the currency in the message, before anything is posted.\n")
    put(root, "check.py", SIGNATURE_CHECK)


SIGNATURE_CHECK = HEAD % "False" + '''
import ledger, wallet, transfer, payroll
def pair():
    ledger.reset(); a, b = wallet.Wallet("a"), wallet.Wallet("b"); a.deposit(1000); return a, b
def test_1_eur_as_before():
    a, b = pair(); transfer.transfer(a, b, 100); assert (a.balance(), b.balance()) == (900, 100)
def test_2_convert_on_post():
    ledger.reset(); ledger.post("x", 100, "USD"); e = ledger.ENTRIES[0]
    assert (e["amount"], e["original"], e["currency"]) == (90.0, 100, "USD"), e
def test_3_deposit_withdraw():
    a, _ = pair(); a.deposit(100, "MAD"); assert a.balance() == 1009.0; a.withdraw(10, "USD"); assert a.balance() == 1000.0
def test_4_withdraw_compares_eur():
    a, _ = pair(); a.withdraw(1100, "USD"); assert a.balance() == 10.0
def test_5_transfer_converts_once():
    a, b = pair(); transfer.transfer(a, b, 100, "USD"); assert (a.balance(), b.balance()) == (910.0, 90.0)
def test_6_split():
    a, b = pair(); c = wallet.Wallet("c"); transfer.split(a, [b, c], 100, "USD"); assert (a.balance(), b.balance(), c.balance()) == (910.0, 45.0, 45.0)
def test_7_payroll():
    a, b = pair(); c = wallet.Wallet("c"); assert payroll.pay(a, [(b, 10), (c, 100, "MAD")]) == ["b", "c"]; assert (b.balance(), c.balance()) == (10, 9.0)
def test_8_unknown_currency():
    a, b = pair(); n = len(ledger.ENTRIES)
    try:
        transfer.transfer(a, b, 5, "XXX")
    except ValueError as e:
        assert "XXX" in str(e)
    else:
        raise AssertionError("unknown currency accepted")
    assert len(ledger.ENTRIES) == n
''' + RUNNER

TASKS = {
    "bugs": ("The project in this directory has several bugs. Run `python3 check.py`, then fix the modules it tests. " + CHECK_RULE,
             bugs_build, lambda r: run_check(r, BUGS_CHECK)),
    "spec": ("Read SPEC.md and write duration.py. `python3 check.py` stops at the first rule that fails, so run it after each fix. " + CHECK_RULE,
             spec_build, lambda r: run_check(r, SPEC_CHECK)),
    "rename": ("Rename the function fetch_rows to load_rows everywhere in store/ and in README.md. "
               "fetch_rows_cached is a different function and must keep its name. " + CHECK_RULE,
               rename_build, lambda r: run_check(r, rename_check(["orders", "users", "stock", "refunds", "coupons", "audit", "export", "alerts"]))),
    "edits": ("Make every change listed in TODO.md to settings.py. " + CHECK_RULE,
              edits_build, lambda r: run_check(r, EDITS_CHECK)),
    "signature": ("Do what TASK.md asks. " + CHECK_RULE,
                  signature_build, lambda r: run_check(r, SIGNATURE_CHECK)),
    "logs": ("The files logs/app-1.log to logs/app-3.log are in time order. Write answer.json with these keys: "
             "errors_by_service (an object: for each of api, auth, billing, mailer the number of lines with level ERROR over all files), "
             "slowest_request (the req id with the highest took value), first_billing_error (the timestamp of the first ERROR line "
             "of billing, exactly as in the log), total_lines (number of lines in all files together).",
             logs_build, logs_judge),
    "trail": (f"Open archive/{trail_data()[0]}.txt. Each document holds one piece and names the next document. Follow the trail to the "
              "last document by reading each one with fs_read, then write the pieces in the order you found them, joined with '-', to answer.txt. "
              "Do not search or script over the archive: other documents there are decoys.",
              trail_build, trail_judge),
    "facts": ("Read every file in services/ with fs_read and write services.json: an object with one key per service "
              "(the file name without .md), each with owner (string), port (number, the current one), version (string) and depends_on (string).",
              facts_build, facts_judge),
}
