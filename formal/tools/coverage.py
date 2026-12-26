#!/usr/bin/env python3
"""Model coverage of the LoRaMesher firmware by the Lean model.

Run from anywhere:

    python formal/tools/coverage.py              # rewrite COVERAGE.md, coverage.json, README block
    python formal/tools/coverage.py --check      # fail when they are out of date or a tag is stale
    python formal/tools/coverage.py --functions  # print the C++ function list with the rule's verdict

Python 3, standard library only.

What is counted
---------------
1. C++ functions. Every function body in the files of SCOPE below is found by
   a small scanner (no compiler). A function is "non-trivial" by the rule in
   `is_trivial`.
2. Mirror tags. A Lean line of the form

       -- mirrors: src/<path>::<Class>::<Function>

   placed above a declaration (above its doc comment) says that the
   declaration mirrors that C++ function. Several tag lines may stand above
   one declaration. For an overloaded function, `#2`, `#3` ... after the
   name selects the second, third ... body of that name in the file. A free
   function has no class part. A note in parentheses may follow, for example
   `(partial)` or `(called function)`. A tag that names a function that the
   scanner does not find is an error, so the mapping cannot rot silently.
3. Theorems. A theorem counts for a tagged definition when its statement
   (the text between `theorem` and the `:=` that starts the proof) names the
   definition, in the same component folder. See `theorem_refs` for the
   exact matching and its limits.
4. The property checklist of `tools/properties.json`.

Limits of the scanner (regular expressions and brace matching, no C++ parser)
----------------------------------------------------------------------------
- Lambdas and local classes inside a function body are part of that function.
- Function bodies produced by macros are not seen.
- Code inside `#if` / `#else` branches is all scanned, whatever the condition.
- A class member defined inside a class nested in a function is not seen.
- Overloads are told apart by their order in the file only.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections import OrderedDict, defaultdict
from pathlib import Path

FORMAL = Path(__file__).resolve().parent.parent
REPO = FORMAL.parent
SRC = REPO / "src"


# ---------------------------------------------------------------------------
# Scope: which C++ files are counted, and the component each one belongs to.
# The first matching prefix wins. Files of `src/` outside these prefixes
# (hardware drivers, operating system layer, mocks, logging, configuration
# of the build) are out of scope: the model does not try to mirror them.
# ---------------------------------------------------------------------------
SCOPE = [
    ("src/protocols/lora_mesh/routing/", "Routing"),
    ("src/protocols/lora_mesh/interfaces/i_routing_table.hpp", "Routing"),
    ("src/types/protocols/lora_mesh/network_node_route", "Routing"),
    ("src/types/protocols/lora_mesh/sliding_window_pdr.hpp", "Routing"),
    ("src/protocols/lora_mesh/services/slot_scheduler", "Slots and superframe"),
    ("src/protocols/lora_mesh/services/slot_tx_budget.hpp", "Slots and superframe"),
    ("src/protocols/lora_mesh/services/subslot_scheduler", "Slots and superframe"),
    ("src/protocols/lora_mesh/services/superframe_service", "Slots and superframe"),
    ("src/protocols/lora_mesh/services/sync_beacon_service", "Slots and superframe"),
    ("src/types/protocols/lora_mesh/slot_allocation", "Slots and superframe"),
    ("src/types/protocols/lora_mesh/subslot_config.hpp", "Slots and superframe"),
    ("src/types/protocols/lora_mesh/superframe", "Slots and superframe"),
    ("src/protocols/lora_mesh/services/message_cache.hpp", "Reliability and queues"),
    ("src/protocols/lora_mesh/services/message_queue_service", "Reliability and queues"),
    ("src/protocols/lora_mesh/services/reliable_messaging", "Reliability and queues"),
    ("src/protocols/reliability/", "Reliability and queues"),
    ("src/types/protocols/lora_mesh/path_rtt.hpp", "Reliability and queues"),
    ("src/types/messages/", "Wire formats"),
    ("src/utils/byte_operations.h", "Wire formats"),
    ("src/types/power/", "Persistence, power, address"),
    ("src/types/storage/", "Persistence, power, address"),
    ("src/utils/address_generator", "Persistence, power, address"),
    ("src/types/configurations/", "Configuration"),
    ("src/security/", "Security (frames with a network key)"),
    ("src/utils/lora_airtime.hpp", "Time and air time helpers"),
    ("src/utils/time_utils.hpp", "Time and air time helpers"),
    ("src/protocols/lora_mesh/", "Protocol core"),
    ("src/protocols/lora_mesh_protocol", "Protocol core"),
    ("src/types/protocols/lora_mesh/", "Protocol core"),
    ("src/protocols/", "Other protocol code and public API"),
    ("src/types/", "Other protocol code and public API"),
    ("src/loramesher.cpp", "Other protocol code and public API"),
]
COMPONENT_ORDER = [
    "Protocol core",
    "Routing",
    "Slots and superframe",
    "Reliability and queues",
    "Wire formats",
    "Persistence, power, address",
    "Configuration",
    "Security (frames with a network key)",
    "Time and air time helpers",
    "Other protocol code and public API",
]
EXTENSIONS = (".cpp", ".hpp", ".h")
README_BEGIN = "<!-- coverage:begin (written by tools/coverage.py, do not edit by hand) -->"
README_END = "<!-- coverage:end -->"
STATUSES = ["any size", "bounded", "examples", "not modelled"]
# Hand-written page that says which firmware the model was written against
# and what it does not have. It is copied into COVERAGE.md as it is.
MODEL_STATE = "tools/model_state.md"


class CoverageError(Exception):
    pass


# ---------------------------------------------------------------------------
# C++ side
# ---------------------------------------------------------------------------
def strip_cpp(text: str) -> str:
    """Blank out comments, string and character literals and preprocessor
    lines. Newlines are kept, so line numbers stay valid."""
    out = []
    i, n = 0, len(text)
    line_start = True
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if c == "/" and nxt == "*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:end]))
            i = end
            continue
        if c == "#" and line_start:
            # preprocessor line with its continuation lines
            while i < n:
                if text[i] == "\n":
                    if out and i > 0 and text[i - 1] == "\\":
                        out.append("\n")
                        i += 1
                        continue
                    break
                out.append(" ")
                i += 1
            continue
        if c == 'R' and nxt == '"':
            m = re.match(r'R"([^()\\ ]{0,16})\(', text[i:])
            if m:
                close = ")" + m.group(1) + '"'
                end = text.find(close, i)
                end = n if end < 0 else end + len(close)
                out.append("".join(ch if ch == "\n" else " " for ch in text[i:end]))
                i = end
                continue
        if c == '"' or (c == "'" and not (i > 0 and text[i - 1].isalnum())):
            # the test on the previous character keeps digit separators (1'000)
            q = c
            out.append(q)
            i += 1
            while i < n and text[i] != q and text[i] != "\n":
                if text[i] == "\\":
                    out.append(" ")
                    i += 1
                out.append(" ")
                i += 1
            if i < n and text[i] == q:
                out.append(q)
                i += 1
            line_start = False
            continue
        out.append(c)
        if c == "\n":
            line_start = True
        elif not c.isspace():
            line_start = False
        i += 1
    return "".join(out)


_HEAD_NOISE = re.compile(r"^\s*(?:(?:public|private|protected)\s*:\s*)+")
_TEMPLATE = re.compile(r"^\s*template\s*<")
_TRAILERS = {"const", "override", "final", "noexcept", "volatile", "mutable"}
_NOT_FUNCTIONS = {"if", "for", "while", "switch", "catch", "return", "sizeof", "do", "else"}


def _match_brace(text: str, i: int) -> int:
    """Index of the `}` that closes the `{` at `i` (text already stripped)."""
    depth = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return n - 1


def _drop_template_prefix(head: str) -> str:
    while True:
        m = _TEMPLATE.match(head)
        if not m:
            return head
        depth, i = 0, m.end() - 1
        while i < len(head):
            if head[i] == "<":
                depth += 1
            elif head[i] == ">":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        head = head[i + 1:]


def _function_name(head: str):
    """Name of the function a head declares, or None. `head` is the text of
    a declaration up to the `{` of its body."""
    m = re.search(r"\boperator\b\s*(\(\s*\)|\[\s*\]|[^\s(]+(?:\s+[\w:]+)*?)\s*\(", head)
    if m:
        qual = re.search(r"((?:[A-Za-z_]\w*::)+)\s*operator\b", head)
        return (qual.group(1) if qual else "") + "operator" + re.sub(r"\s+", "", m.group(1))
    depth_par = depth_ang = 0
    i = 0
    while i < len(head):
        c = head[i]
        if c == "(":
            if depth_par == 0 and depth_ang == 0:
                before = head[:i].rstrip()
                m = re.search(r"((?:[A-Za-z_]\w*(?:<[^<>]*>)?::)*~?[A-Za-z_]\w*)$", before)
                if not m:
                    return None
                name = re.sub(r"<[^<>]*>", "", m.group(1))
                if name.split("::")[-1] in _NOT_FUNCTIONS:
                    return None
                return name
            depth_par += 1
        elif c == ")":
            depth_par -= 1
        elif c == "<" and depth_par == 0:
            depth_ang += 1
        elif c == ">" and depth_par == 0 and depth_ang > 0 and head[i - 1] != "-":
            depth_ang -= 1
        i += 1
    return None


def _in_init_list(head: str) -> bool:
    """True when `head` has reached a constructor initialiser list: a single
    `:` after the closing parenthesis of the parameter list."""
    depth = 0
    seen_close = False
    i = 0
    while i < len(head):
        c = head[i]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                seen_close = True
        elif c == ":" and depth == 0 and seen_close:
            if head[i + 1:i + 2] == ":" or head[i - 1:i] == ":":
                i += 1
            else:
                return True
        i += 1
    return False


def scan_functions(text: str):
    """All function bodies of one C++ file.
    Returns a list of dicts: name (qualified with its class), line, end, body."""
    s = strip_cpp(text)
    n = len(s)
    found = []
    line_of = [0]
    for idx, ch in enumerate(s):
        if ch == "\n":
            line_of.append(idx + 1)

    def lineno(pos: int) -> int:
        lo, hi = 0, len(line_of) - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if line_of[mid] <= pos:
                lo = mid
            else:
                hi = mid - 1
        return lo + 1

    def walk(start: int, end: int, classes: list):
        i = start
        head_start = start
        paren = 0
        while i < end:
            c = s[i]
            if c == "(":
                paren += 1
            elif c == ")":
                paren -= 1
            elif c == "{" and paren > 0:
                # braces inside a parameter list: a default argument `= {}`
                i = _match_brace(s, i) + 1
                continue
            elif c == ";":
                head_start = i + 1
            elif c == "}":
                head_start = i + 1
            elif c == "{":
                raw = s[head_start:i]
                head = _drop_template_prefix(_HEAD_NOISE.sub("", raw))
                close = _match_brace(s, i)
                stripped = head.strip()
                first = re.match(r"(?:\[\[[^\]]*\]\]\s*)*(?:inline\s+|static\s+|constexpr\s+|typedef\s+|export\s+)*(\w+)", stripped)
                word = first.group(1) if first else ""
                has_paren = "(" in stripped
                if word == "namespace" or stripped.startswith("extern"):
                    walk(i + 1, close, classes)
                    i = close + 1
                    head_start = i
                    continue
                if word == "enum":
                    i = close + 1
                    continue  # the head goes on to the `;` of the enum
                if word in ("class", "struct", "union") and not has_paren:
                    m = re.match(r"(?:class|struct|union)\s+(?:\[\[[^\]]*\]\]\s*)?(?:alignas\s*\([^)]*\)\s*)?([A-Za-z_]\w*)?", stripped)
                    walk(i + 1, close, classes + [m.group(1) or "(anonymous)"])
                    i = close + 1
                    continue  # up to the `;` that ends the class
                if has_paren and _in_init_list(stripped):
                    prev = re.search(r"([A-Za-z_]\w*|[>\]])\s*$", stripped)
                    if prev and prev.group(1) not in _TRAILERS and not stripped.rstrip().endswith(")"):
                        # brace initialiser of a member (`member_{value}`)
                        i = close + 1
                        continue
                before_paren = re.sub(r"\boperator\b.*", "", stripped.split("(")[0])
                top_eq = re.search(r"(?<![=!<>+\-*/%&|^])=(?!=)", before_paren)
                name = None if top_eq else (_function_name(stripped) if has_paren else None)
                if name:
                    clean = _HEAD_NOISE.sub("", raw)
                    pos = head_start + (len(raw) - len(clean)) + (len(clean) - len(clean.lstrip()))
                    qual = name if "::" in name else "::".join(classes + [name])
                    found.append({
                        "name": qual,
                        "line": lineno(pos),
                        "end": lineno(close),
                        "body": s[i + 1:close],
                    })
                i = close + 1
                head_start = i
                continue
            i += 1
    walk(0, n, [])
    return found


_TEMPLATE_ARGS = re.compile(r"<[\w:\s,*]*>")
_OPERATORS = re.compile(
    r"==|!=|<=|>=|&&|\|\||<<|>>|[+%^|<>~]|(?<=[\w)\]])\s*[-*/]|(?<=[\w)\]])\s+&\s+(?=[\w(])")


def body_metrics(body: str):
    """Statements, branch points and operators of a body (comments and
    literals are already blank). Statements are `;` outside parentheses.
    Operators are arithmetic, comparison, logic and bit operators. `->`,
    `::` and template arguments are removed first. A unary `*`, `-`, `&`
    or `!` is not counted."""
    depth = 0
    statements = 0
    for ch in body:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        elif ch == ";" and depth <= 0:
            statements += 1
    branches = len(re.findall(r"\b(?:if|for|while|switch|case|catch)\b", body))
    branches += len(re.findall(r"\?", body))
    plain = body.replace("->", " . ").replace("::", " ")
    for _ in range(3):
        plain = _TEMPLATE_ARGS.sub(" ", plain)
    operators = len(_OPERATORS.findall(plain))
    return statements, branches, operators


ACCESSOR_PREFIX = re.compile(r"^(?:Get|Set|Is|Has|get|set|is|has)(?=[A-Z_]|$)")
TEXT_HELPER = re.compile(r"(?:String|^Print|^Log[A-Z]\w*|^message|^name)$")


def is_trivial(name: str, statements: int, branches: int, operators: int):
    """The rule for "non-trivial". Returns the reason a function is trivial,
    or None when it is counted.

    Trivial, not counted:
      1. constructors, destructors and operators,
      2. test hooks: the name ends with `ForTest` or starts with `Test`,
      3. text helpers: the name ends with `String`, or is `Print`, `message`
         or `name`, or starts with `Log`,
      4. plain bodies: at most one statement, no branch, no operator (a
         getter, a setter, a call passed on to another object),
      5. guarded accessors: the name starts with Get, Set, Is or Has, and the
         body has at most three statements, at most one branch and no
         operator (the usual "return a default when the object is missing").
    Everything else is non-trivial.
    """
    parts = name.split("::")
    last = parts[-1]
    if last.startswith("operator"):
        return "operator"
    if last.startswith("~") or (len(parts) >= 2 and parts[-2] == last):
        return "constructor or destructor"
    if last.endswith("ForTest") or re.match(r"Test[A-Z]", last):
        return "test hook"
    if TEXT_HELPER.search(last):
        return "text helper"
    if statements <= 1 and branches == 0 and operators == 0:
        return "plain body"
    if ACCESSOR_PREFIX.match(last) and statements <= 3 and branches <= 1 and operators == 0:
        return "guarded accessor"
    return None


def component_of(rel: str):
    for prefix, comp in SCOPE:
        if rel.startswith(prefix):
            return comp
    return None


def collect_cpp(src: Path):
    """OrderedDict file -> list of functions, for the files in scope."""
    files = OrderedDict()
    if not src.is_dir():
        raise CoverageError("C++ source folder not found: %s" % src)
    for path in sorted(src.rglob("*"), key=lambda q: q.as_posix()):
        if not path.is_file() or path.suffix not in EXTENSIONS:
            continue
        rel = "src/" + path.relative_to(src).as_posix()
        comp = component_of(rel)
        if comp is None:
            continue
        funcs = scan_functions(path.read_text(encoding="utf-8", errors="replace"))
        seen = defaultdict(int)
        for f in funcs:
            seen[f["name"]] += 1
            f["ordinal"] = seen[f["name"]]
            st, br, ops = body_metrics(f["body"])
            f["statements"], f["branches"], f["operators"] = st, br, ops
            f["trivial"] = is_trivial(f["name"], st, br, ops)
            f["lines"] = f["end"] - f["line"] + 1
            f["file"] = rel
            f["component"] = comp
            del f["body"]
        for f in funcs:
            f["id"] = "%s::%s" % (rel, f["name"]) + ("#%d" % f["ordinal"] if f["ordinal"] > 1 else "")
        files[rel] = funcs
    return files


# ---------------------------------------------------------------------------
# Lean side
# ---------------------------------------------------------------------------
TAG = re.compile(r"^\s*--\s*mirrors:\s*(\S+)(?:\s+\(([^()]*)\))?\s*$")
TAG_LOOSE = re.compile(r"^\s*--\s*mirrors?\b", re.I)
DECL = re.compile(
    r"^(?:@\[[^\]]*\]\s*)*(?:(?:private|protected|noncomputable|partial|unsafe)\s+)*"
    r"(def|abbrev|structure|inductive|class|instance|theorem|lemma|opaque)\s+([^\s:({\[]+)")


def strip_lean_comments(text: str) -> str:
    """Blank out block comments (nested) and line comments, keep newlines."""
    out = []
    i, n, depth = 0, len(text), 0
    while i < n:
        two = text[i:i + 2]
        if two == "/-":
            depth += 1
            out.append("  ")
            i += 2
            continue
        if two == "-/" and depth > 0:
            depth -= 1
            out.append("  ")
            i += 2
            continue
        c = text[i]
        if depth > 0:
            out.append("\n" if c == "\n" else " ")
            i += 1
            continue
        if two == "--":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if c == '"':
            out.append(c)
            i += 1
            while i < n and text[i] != '"':
                if text[i] == "\\":
                    out.append(" ")
                    i += 1
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append('"')
                i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def statement_of(text: str) -> str:
    """The statement of a theorem: its text up to the `:=` that starts the
    proof. A `:=` inside brackets, or one that belongs to a `let` of the
    statement, does not end it."""
    depth = 0
    lets = 0
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in "([{⟨":
            depth += 1
        elif c in ")]}⟩":
            depth -= 1
        elif depth == 0 and text.startswith(":=", i):
            if lets > 0:
                lets -= 1
            else:
                return text[:i]
        elif depth == 0 and text.startswith("let", i) and not (i > 0 and (text[i - 1].isalnum() or text[i - 1] in "_.")) \
                and not text[i + 3:i + 4].isalnum() and text[i + 3:i + 4] != "_":
            lets += 1
        elif depth == 0 and c == "|" and i > 0 and text[i - 1] == "\n":
            return text[:i]  # proof by pattern matching, no `:=`
        i += 1
    return text


def collect_lean(root: Path):
    """Reads every Lean file of the model.
    Returns (tags, theorems, folders):
      tags: list of dicts target, folder, file, line, decl
      theorems: list of dicts folder, file, name, statement
      folders: OrderedDict folder -> {files, definitions, theorems}
    """
    tags, theorems = [], []
    folders = OrderedDict()
    problems = []
    for path in sorted((root / "LoRaMesher").rglob("*.lean"), key=lambda q: q.as_posix()):
        rel = path.relative_to(root).as_posix()
        parts = path.relative_to(root / "LoRaMesher").parts
        if len(parts) < 2:
            continue
        folder = parts[0]
        info = folders.setdefault(folder, {"files": 0, "definitions": 0, "theorems": 0})
        info["files"] += 1
        raw = path.read_text(encoding="utf-8")
        raw_lines = raw.split("\n")
        code_lines = strip_lean_comments(raw).split("\n")
        pending = []
        for idx, line in enumerate(raw_lines):
            m = TAG.match(line)
            if m:
                pending.append((m.group(1), idx + 1, m.group(2) or ""))
                continue
            if TAG_LOOSE.match(line) and not code_lines[idx].strip():
                problems.append("%s:%d: malformed mirror tag: %s" % (rel, idx + 1, line.strip()))
                continue
            d = DECL.match(code_lines[idx])
            if not d:
                continue
            kind, name = d.group(1), d.group(2)
            if kind in ("theorem", "lemma"):
                info["theorems"] += 1
                j = idx + 1
                while j < len(code_lines) and j - idx < 120 and not DECL.match(code_lines[j]):
                    j += 1
                stmt = statement_of("\n".join(code_lines[idx:j]))
                theorems.append({"folder": folder, "file": rel, "name": name,
                                 "statement": stmt})
                if pending:
                    problems.append("%s:%d: mirror tag above a theorem (%s). Tag a definition."
                                    % (rel, idx + 1, name))
                    pending = []
            else:
                if kind != "instance":
                    info["definitions"] += 1
                for target, tline, note in pending:
                    tags.append({"target": target, "folder": folder, "file": rel,
                                 "line": tline, "decl": name, "note": note})
                pending = []
        if pending:
            problems.append("%s:%d: mirror tag with no declaration after it" % (rel, pending[0][1]))
    if problems:
        raise CoverageError("Mirror tag problems:\n  " + "\n  ".join(problems))
    return tags, theorems, folders


def theorem_refs(decl: str, folder: str, theorems):
    """Names of the theorems of `folder` whose statement names `decl`.

    A definition `A.f` is found as the text `A.f`, and as a method call
    `x.f` (any `.f` that follows an identifier, `)` or `]`). A definition
    `f` without a dot is found as the word `f` that is not part of a longer
    dotted name. Limits: only the statement is read, so a theorem about a
    function that calls `f` does not count for `f`. The method call form
    can count a theorem for two structures that share a method name.
    """
    last = decl.split(".")[-1]
    esc_full, esc_last = re.escape(decl), re.escape(last)
    if "." in decl:
        pat = re.compile(r"(?<![\w.])(?:\w+\.)*%s(?![\w'])|(?<=[\w)\]])\.%s(?![\w'.])"
                         % (esc_full, esc_last))
    else:
        pat = re.compile(r"(?<![\w.'])(?:\w+\.)*?%s(?![\w'])" % esc_last)
    return [t["name"] for t in theorems if t["folder"] == folder and pat.search(t["statement"])]


# ---------------------------------------------------------------------------
# Putting both sides together
# ---------------------------------------------------------------------------
def round_tens(n: int) -> int:
    return int(n + 5) // 10 * 10


def pct(a: int, b: int) -> str:
    return "0" if b == 0 else "%d" % round(100.0 * a / b)


def build(src: Path, formal: Path):
    files = collect_cpp(src)
    tags, theorems, folders = collect_lean(formal)
    by_id = {}
    by_base = defaultdict(list)
    for funcs in files.values():
        for f in funcs:
            by_id[f["id"]] = f
            by_base["%s::%s" % (f["file"], f["name"])].append(f)
    stale = []
    mirrors = defaultdict(list)  # function id -> [tag]
    for t in tags:
        target = t["target"]
        f = by_id.get(target)
        if f is None and "#" not in target and len(by_base.get(target, [])) == 1:
            f = by_base[target][0]
        if f is None:
            hint = ""
            fname = target.split("::")[0]
            last = re.sub(r"#\d+$", "", target).split("::")[-1]
            if fname not in files:
                hint = " (file not found or out of scope)"
            else:
                near = sorted({g["id"] for g in files[fname] if g["name"].split("::")[-1] == last})
                if near:
                    hint = " (did you mean %s?)" % ", ".join(near)
            stale.append("%s:%d: no C++ function %s%s" % (t["file"], t["line"], target, hint))
            continue
        mirrors[f["id"]].append(t)
    if stale:
        raise CoverageError(
            "Stale mirror tags: the C++ function named by the tag does not exist.\n"
            "Fix the tag (the function was renamed or moved) or remove it.\n  "
            + "\n  ".join(stale))
    thm_cache = {}

    def thms_for(tag):
        key = (tag["folder"], tag["decl"])
        if key not in thm_cache:
            thm_cache[key] = theorem_refs(tag["decl"], tag["folder"], theorems)
        return thm_cache[key]
    rows = []
    for rel, funcs in files.items():
        for f in funcs:
            ms = mirrors.get(f["id"], [])
            names = []
            for t in ms:
                for nm in thms_for(t):
                    full = "%s.%s" % (t["folder"], nm)
                    if full not in names:
                        names.append(full)
            rows.append({
                "id": f["id"], "file": rel, "component": f["component"], "name": f["name"],
                "line": f["line"], "lines": f["lines"], "statements": f["statements"],
                "branches": f["branches"], "trivial": f["trivial"],
                "mirrors": ["%s: %s" % (t["file"][len("LoRaMesher/"):-len(".lean")], t["decl"])
                            + (" (%s)" % t["note"] if t["note"] else "") for t in ms],
                "direct": any(not t["note"] for t in ms),
                "theorems": names,
            })
    props = json.loads((formal / "tools" / "properties.json").read_text(encoding="utf-8"))
    for p in props["questions"]:
        if p["status"] not in STATUSES:
            raise CoverageError("properties.json: question %s has unknown status %r (allowed: %s)"
                                % (p["id"], p["status"], ", ".join(STATUSES)))
        known = {"%s.%s" % (t["folder"], t["name"]) for t in theorems}
        gone = [n for n in p.get("theorems", []) if n not in known]
        if gone:
            raise CoverageError("properties.json: question %s names theorems that do not exist: %s"
                                % (p["id"], ", ".join(gone)))
    return rows, tags, theorems, folders, props


def summarise(rows, tags, theorems, folders, props):
    nt = [r for r in rows if not r["trivial"]]
    mirrored = [r for r in nt if r["mirrors"]]
    with_thm = [r for r in mirrored if r["theorems"]]
    triv_mirrored = [r for r in rows if r["trivial"] and r["mirrors"]]
    indirect = [r for r in mirrored if not r["direct"]]

    def group(key, order=None):
        d = OrderedDict()
        for k in (order or []):
            d[k] = {"functions": 0, "mirrored": 0, "with_theorem": 0, "trivial": 0}
        for r in rows:
            g = d.setdefault(r[key], {"functions": 0, "mirrored": 0, "with_theorem": 0, "trivial": 0})
            if r["trivial"]:
                g["trivial"] += 1
                continue
            g["functions"] += 1
            if r["mirrors"]:
                g["mirrored"] += 1
                if r["theorems"]:
                    g["with_theorem"] += 1
        return d
    comps = group("component", COMPONENT_ORDER)
    per_file = group("file")
    tagged_decls = {(t["folder"], t["decl"], t["file"]) for t in tags}
    folder_stats = OrderedDict()
    for name, info in folders.items():
        folder_stats[name] = dict(info)
        folder_stats[name]["tags"] = sum(1 for t in tags if t["folder"] == name)
        folder_stats[name]["tagged_definitions"] = sum(1 for d in tagged_decls if d[0] == name)
        folder_stats[name]["functions_mirrored"] = len(
            {r["id"] for r in nt for m in r["mirrors"] if m.split("/")[0] == name})
    status_count = OrderedDict((s, 0) for s in STATUSES)
    for p in props["questions"]:
        status_count[p["status"]] += 1
    # Sizes are rounded to tens so that a small edit of a C++ function does
    # not make the committed files out of date.
    unmirrored = sorted((r for r in nt if not r["mirrors"]),
                        key=lambda r: (-round_tens(r["lines"]), r["id"]))
    return {
        "schema": 1,
        "scope": sorted({p for p, _ in SCOPE}),
        "rule": {
            "non_trivial": "not a constructor, destructor, operator or test hook, and "
                           "the body has a branch, an operator or more than one statement",
        },
        "totals": {
            "function_bodies": len(rows),
            "trivial": len(rows) - len(nt),
            "non_trivial": len(nt),
            "mirrored": len(mirrored),
            "mirrored_percent": int(pct(len(mirrored), len(nt))),
            "mirrored_only_in_part": len(indirect),
            "mirrored_with_theorem": len(with_thm),
            "mirrored_with_theorem_percent_of_mirrored": int(pct(len(with_thm), len(mirrored))),
            "mirrored_with_theorem_percent_of_all": int(pct(len(with_thm), len(nt))),
            "trivial_functions_with_a_mirror": len(triv_mirrored),
            "mirror_tags": len(tags),
            "tagged_definitions": len(tagged_decls),
            "lean_theorems": len(theorems),
            "lean_definitions": sum(i["definitions"] for i in folders.values()),
            "lean_files": sum(i["files"] for i in folders.values()),
        },
        "properties": {
            "by_status": status_count,
            "questions": props["questions"],
        },
        "components": comps,
        "files": per_file,
        "lean_folders": folder_stats,
        "largest_unmirrored": [
            {"id": r["id"], "lines_about": round_tens(r["lines"]), "component": r["component"]}
            for r in unmirrored[:40]],
        "functions": [
            {k: r[k] for k in ("id", "component", "mirrors", "theorems")}
            for r in nt],
        "trivial_with_mirror": [{"id": r["id"], "mirrors": r["mirrors"]} for r in triv_mirrored],
    }


# ---------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------
def badge(s) -> str:
    t = s["totals"]
    return ("Model coverage: %d%% of functions mirrored (%d of %d), %d theorems"
            % (t["mirrored_percent"], t["mirrored"], t["non_trivial"], t["lean_theorems"]))


def readme_block(s) -> str:
    t = s["totals"]
    st = s["properties"]["by_status"]
    n_q = len(s["properties"]["questions"])
    lines = [
        README_BEGIN,
        "**%s**" % badge(s),
        "",
        "| Measure | Value |",
        "|---|---|",
        "| Non-trivial C++ functions that have a Lean mirror | %d of %d (%d %%) |"
        % (t["mirrored"], t["non_trivial"], t["mirrored_percent"]),
        "| Mirrored functions with at least one theorem about their mirror | %d of %d (%d %% of the mirrored, %d %% of all) |"
        % (t["mirrored_with_theorem"], t["mirrored"],
           t["mirrored_with_theorem_percent_of_mirrored"], t["mirrored_with_theorem_percent_of_all"]),
        "| Protocol questions of the checklist (%d) | %s |"
        % (n_q, ", ".join("%d %s" % (st[k], k) for k in STATUSES)),
        "| Theorems in the model | %d in %d files |" % (t["lean_theorems"], t["lean_files"]),
        "",
        "These numbers count functions that have a model. They do not say that the model is",
        "faithful, and a theorem is a statement about the model. The mirrors were written against",
        "an earlier firmware. What the model does not have, and the details per component and per",
        "file: [COVERAGE.md](COVERAGE.md).",
        README_END,
    ]
    return "\n".join(lines)


def table(header, rows):
    out = ["| " + " | ".join(header) + " |", "|" + "---|" * len(header)]
    for r in rows:
        out.append("| " + " | ".join(str(c) for c in r) + " |")
    return out


def coverage_md(s, model_state: str = "") -> str:
    t = s["totals"]
    st = s["properties"]["by_status"]
    L = []
    A = L.append
    A("# Model coverage")
    A("")
    A("Written by `tools/coverage.py`. Do not edit by hand: run the script.")
    A("")
    A("**%s**" % badge(s))
    A("")
    A("## What the numbers mean")
    A("")
    A("- The first number is the share of non-trivial C++ functions for which the Lean model has")
    A("  a definition that mirrors them. A definition says which function it mirrors with a line")
    A("  `-- mirrors: src/<file>::<Class>::<Function>`.")
    A("- The second number is the share of those functions whose mirror is named in the statement")
    A("  of at least one theorem.")
    A("- The third is a checklist of protocol questions with the strength of the answer the model")
    A("  gives today.")
    A("")
    A("What they do not mean. A mirror was written by a person or a tool that read the C++. Nothing")
    A("checks that the mirror and the function behave the same, and a mirror often covers only the")
    A("decision logic of a function (no locks, no task waits, no logging, no callbacks). A theorem is")
    A("a statement about the model. So these numbers measure how much of the firmware has a model.")
    A("They do not measure how correct the firmware is, and a high number is no proof that the")
    A("firmware has no defects.")
    A("")
    if model_state:
        L.extend(model_state.rstrip("\n").split("\n"))
        A("")
    A("## The three numbers")
    A("")
    L.extend(table(["Measure", "Value"], [
        ["Function bodies found in scope", t["function_bodies"]],
        ["Trivial, not counted", t["trivial"]],
        ["Non-trivial functions", t["non_trivial"]],
        ["1. With a Lean mirror", "%d of %d (%d %%)" % (t["mirrored"], t["non_trivial"], t["mirrored_percent"])],
        ["of which the tag itself says the mirror is partial or indirect", t["mirrored_only_in_part"]],
        ["2. Mirrored and with at least one theorem",
         "%d of %d mirrored (%d %%), which is %d %% of all non-trivial functions"
         % (t["mirrored_with_theorem"], t["mirrored"],
            t["mirrored_with_theorem_percent_of_mirrored"], t["mirrored_with_theorem_percent_of_all"])],
        ["3. Protocol questions", ", ".join("%d %s" % (st[k], k) for k in STATUSES)],
    ]))
    A("")
    A("Also: %d mirror tags on %d Lean definitions, %d theorems and %d definitions in %d Lean files."
      % (t["mirror_tags"], t["tagged_definitions"], t["lean_theorems"], t["lean_definitions"], t["lean_files"]))
    A("%d trivial functions also have a mirror. They are in no count above."
      % t["trivial_functions_with_a_mirror"])
    A("")
    A("A tag can end with a note in parentheses, for example `(partial)`, `(reduced)`,")
    A("`(called function)` or `(field layout)`. The note says that the definition mirrors only a")
    A("part of the function, a reduced form of it, or the function it calls. Such a function still")
    A("counts as mirrored, and the row above says how many have no other mirror.")
    A("")
    A("## Scope and rule")
    A("")
    A("Scope: the `.cpp`, `.hpp` and `.h` files under `src/protocols/`, `src/types/`, and the files")
    A("`src/loramesher.cpp`, `src/utils/byte_operations.h`, `src/utils/address_generator.*`,")
    A("`src/utils/lora_airtime.hpp`, `src/utils/time_utils.hpp`. The hardware drivers, the operating")
    A("system layer, the mocks and the logging are out of scope.")
    A("")
    A("A function is trivial, and is not counted, when it is a constructor, a destructor, an")
    A("operator, a test hook (name ends with `ForTest` or starts with `Test`), a text helper (name")
    A("ends with `String`, starts with `Log`, or is `Print`, `message` or `name`), a plain body (at")
    A("most one statement, no branch, no arithmetic, comparison, logic or bit operator), or a guarded")
    A("accessor (name starts with Get, Set, Is or Has, at most three statements, at most one branch,")
    A("no operator). Every other function is non-trivial. A function whose body is commented out is")
    A("trivial by this rule. The functions are found with regular expressions and brace matching, with no")
    A("C++ parser: lambdas belong to the function around them, bodies made by macros are not seen,")
    A("and overloads are told apart by their order in the file.")
    A("")
    A("## Per component")
    A("")
    rows = []
    for name, g in s["components"].items():
        rows.append([name, g["functions"], g["mirrored"], pct(g["mirrored"], g["functions"]) + " %",
                     g["with_theorem"], g["trivial"]])
    rows.append(["**Total**", t["non_trivial"], t["mirrored"], "%d %%" % t["mirrored_percent"],
                 t["mirrored_with_theorem"], t["trivial"]])
    L.extend(table(["Component (C++ side)", "Non-trivial functions", "Mirrored", "Share",
                    "With a theorem", "Trivial, skipped"], rows))
    A("")
    A("## Protocol questions")
    A("")
    A("Status: **any size** (proven for every input or every network size, under the hypotheses of")
    A("the theorem), **bounded** (proven for a small or fixed instance), **examples** (checked on")
    A("concrete inputs only), **not modelled**. The list and its sources are in")
    A("`tools/properties.json`, the reasons are in section 2 of")
    A("[reports/lm-coverage-liveness-report.md](reports/lm-coverage-liveness-report.md).")
    A("")
    L.extend(table(["Status", "Questions"], [[k, st[k]] for k in STATUSES]))
    A("")
    L.extend(table(["#", "Question", "Status", "Note"],
                   [[p["id"], p["question"], p["status"], p.get("note", "")]
                    for p in s["properties"]["questions"]]))
    A("")
    A("## Per Lean folder")
    A("")
    A("\"Functions mirrored\" counts the non-trivial C++ functions that a definition of the folder")
    A("mirrors. A function mirrored from two folders counts in both. A design study mirrors few")
    A("functions or none: it models a proposed change.")
    A("")
    L.extend(table(["Folder", "Files", "Definitions", "Theorems", "Tagged definitions", "Functions mirrored"],
                   [[k, v["files"], v["definitions"], v["theorems"], v["tagged_definitions"],
                     v["functions_mirrored"]] for k, v in s["lean_folders"].items()]
                   + [["**Total**", t["lean_files"], t["lean_definitions"], t["lean_theorems"],
                       t["tagged_definitions"], ""]]))
    A("")
    A("## The largest functions with no mirror")
    A("")
    A("The next step to raise the first number. Sizes are lines of the whole definition, rounded")
    A("to tens.")
    A("")
    L.extend(table(["Function", "Lines", "Component"],
                   [["`%s`" % r["id"], "about %d" % r["lines_about"], r["component"]]
                    for r in s["largest_unmirrored"][:25]]))
    A("")
    A("## Per source file")
    A("")
    rows = [[("`%s`" % f), g["functions"], g["mirrored"], pct(g["mirrored"], g["functions"]) + " %",
             g["with_theorem"], g["trivial"]]
            for f, g in sorted(s["files"].items(), key=lambda kv: (-kv[1]["functions"], kv[0]))
            if g["functions"] > 0]
    L.extend(table(["File", "Non-trivial functions", "Mirrored", "Share", "With a theorem",
                    "Trivial, skipped"], rows))
    A("")
    rest = sum(1 for g in s["files"].values() if g["functions"] == 0)
    A("%d more files in scope have only trivial functions or none." % rest)
    A("")
    A("The full list, one entry per non-trivial function with its mirrors and theorems, is in")
    A("[coverage.json](coverage.json).")
    A("")
    return "\n".join(L)


def update_readme(text: str, block: str) -> str:
    if README_BEGIN not in text or README_END not in text:
        raise CoverageError("README.md: the markers %r and %r are missing" % (README_BEGIN, README_END))
    a = text.index(README_BEGIN)
    b = text.index(README_END) + len(README_END)
    return text[:a] + block + text[b:]


def read_norm(path: Path) -> str:
    return path.read_text(encoding="utf-8").replace("\r\n", "\n") if path.exists() else ""


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true",
                    help="write nothing, fail when the committed files are out of date")
    ap.add_argument("--functions", action="store_true",
                    help="print every function found with the verdict of the rule")
    ap.add_argument("--src", type=Path, default=SRC, help="C++ source folder (default: ../src)")
    ap.add_argument("--formal", type=Path, default=FORMAL, help="folder of the Lean model")
    args = ap.parse_args(argv)
    try:
        if args.functions:
            for rel, funcs in collect_cpp(args.src).items():
                for f in funcs:
                    print("%s\t%d\t%d\t%d\t%d\t%d\t%s" % (
                        f["id"], f["line"], f["lines"], f["statements"], f["branches"],
                        f["operators"], f["trivial"] or "non-trivial"))
            return 0
        s = summarise(*build(args.src, args.formal))
        state_path = args.formal / MODEL_STATE
        model_state = read_norm(state_path) if state_path.exists() else ""
        outputs = {
            args.formal / "COVERAGE.md": coverage_md(s, model_state),
            args.formal / "coverage.json": json.dumps(s, indent=1, ensure_ascii=False) + "\n",
        }
        readme = args.formal / "README.md"
        outputs[readme] = update_readme(read_norm(readme), readme_block(s))
    except CoverageError as e:
        print("coverage.py: error: %s" % e, file=sys.stderr)
        return 2
    if args.check:
        bad = [p.name for p, text in outputs.items() if read_norm(p) != text]
        if bad:
            print("coverage.py: out of date: %s. Run `python formal/tools/coverage.py` and commit the result."
                  % ", ".join(bad), file=sys.stderr)
            return 1
        print(badge(s))
        return 0
    for p, text in outputs.items():
        with open(p, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
    print(badge(s))
    return 0


if __name__ == "__main__":
    sys.exit(main())
