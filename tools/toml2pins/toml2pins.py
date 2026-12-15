#!/usr/bin/env python3
"""Convert a TOML filter file to a pin list file for PinnedPropertiesWidget.

The TOML has one [[filters]] table per group:

    [[filters]]
    title = "Inputs"
    [filters.filter]
    master_switch = { combobox = [0.0, 1.0] }
    sensor_noise  = { range = { min = -1e4, max = 1e4, step = 0.1, precision = 1 } }
    friction_pct  = { alias = "Friction", range = { min = 0.0, max = 1.0 } }
    enabled       = {}
    "enabled[0]"  = { alias = "hinge", combobox = [0.0, 1.0] }

and becomes

    @ ExtU_ModelA_*_T

    [Inputs]
    master_switch | combo=0,1
    sensor_noise  | min=-10000 max=10000 step=0.1 precision=1
    friction_pct  | Friction | min=0 max=1
    enabled
    enabled[0]    | hinge    | combo=0,1

Usage:
    python toml2pins.py filters.toml --component "ExtU_ModelA_*_T" -o pins.txt

Warnings go to stderr; see README.md next to this file for every case.
Needs Python 3.11+ (tomllib), or the "tomli" package on an older Python.
"""

from __future__ import annotations

import argparse
import difflib
import math
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field

try:
    import tomllib  # Python 3.11+
except ModuleNotFoundError:  # pragma: no cover - older Python
    try:
        import tomli as tomllib  # type: ignore[no-redef]
    except ModuleNotFoundError:
        sys.exit("toml2pins: needs Python 3.11 or newer (or: pip install tomli)")

ENTRY_KEYS = {"alias", "combobox", "range"}
RANGE_KEYS = {"min", "max", "step", "precision"}
GROUP_KEYS = {"title", "filter"}
OPTION_KEYS = {"min", "max", "step", "decimals", "precision", "combo"}
ELEMENT = re.compile(r"^(?P<base>[^\[\]]+)\[(?P<index>\d+)\]$")


@dataclass
class Line:
    field: str
    name: str = ""
    options: list[str] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)  # written as comments above the line


@dataclass
class Group:
    title: str
    lines: list[Line] = field(default_factory=list)


class Report:
    def __init__(self) -> None:
        self.warnings: list[str] = []

    def warn(self, where: str, text: str) -> None:
        self.warnings.append(f"{where}: {text}")


def number(value: object) -> str | None:
    """A TOML number as the pin list writes it: 1.0 -> "1", 1e4 -> "10000"."""
    if isinstance(value, bool):
        return "1" if value else "0"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        if math.isnan(value) or math.isinf(value):
            return None
        if value.is_integer() and abs(value) < 1e15:
            return str(int(value))
        return repr(value)
    return None


def looks_like_options(text: str) -> bool:
    """Same rule as the widget: every word is key=value (then it reads as options)."""
    tight = re.sub(r"\s*([=,])\s*", r"\1", text)
    words = tight.split()
    return bool(words) and all(w.find("=") > 0 for w in words)


def safe_text(text: str, where: str, what: str, report: Report) -> str:
    """A name or title as the pin list can carry it ('|' splits, ' # ' starts a comment)."""
    out = text.strip()
    if "|" in out:
        report.warn(where, f"'|' in the {what} {text!r} would split the line; written as '/'")
        out = out.replace("|", "/")
    if re.search(r"(^|\s)#(\s|$)", out):
        report.warn(where, f"' # ' in the {what} {text!r} would start a comment; written as '#'")
        out = re.sub(r"(^|\s)#(\s|$)", lambda m: m.group(1) + "#", out)
    if "\n" in out or "\r" in out:
        report.warn(where, f"a line break in the {what} {text!r}; written as a space")
        out = " ".join(out.split())
    return out


def convert_entry(key: str, spec: object, where: str, report: Report) -> Line:
    line = Line(field=key.strip())
    if any(ch.isspace() for ch in line.field) or not line.field:
        report.warn(where, f"the field {key!r} has a space in it; the widget will report the line")
    if "|" in line.field or "#" in line.field:
        report.warn(where, f"the field {key!r} has '|' or '#' in it; the widget will report the line")
    if not isinstance(spec, dict):
        report.warn(where, f"{key!r} is not a {{ … }} table (it is {type(spec).__name__}); written as a plain line")
        line.notes.append(f"was: {key} = {spec!r}")
        return line

    for unknown in sorted(set(spec) - ENTRY_KEYS):
        report.warn(where, f"{key!r}: unknown key {unknown!r} left out")
        line.notes.append(f"left out: {unknown} = {spec[unknown]!r}")

    alias = spec.get("alias")
    if alias is not None:
        if isinstance(alias, str):
            line.name = safe_text(alias, where, "alias", report)
        else:
            report.warn(where, f"{key!r}: alias {alias!r} is not text; left out")

    rng = spec.get("range")
    if rng is not None:
        if not isinstance(rng, dict):
            report.warn(where, f"{key!r}: range {rng!r} is not a {{ min = …, max = … }} table; left out")
        else:
            for unknown in sorted(set(rng) - RANGE_KEYS):
                report.warn(where, f"{key!r}: unknown range key {unknown!r} left out")
                line.notes.append(f"left out: range.{unknown} = {rng[unknown]!r}")
            for k in ("min", "max", "step", "precision"):
                if k not in rng:
                    continue
                text = number(rng[k])
                if text is None:
                    report.warn(where, f"{key!r}: range.{k} = {rng[k]!r} is not a number; left out")
                    continue
                if k == "precision":
                    if not isinstance(rng[k], (int, float)) or not float(rng[k]).is_integer() or rng[k] < 0:
                        report.warn(where, f"{key!r}: precision {rng[k]!r} is not a whole number >= 0; left out")
                        continue
                if k == "step" and float(rng[k]) <= 0:
                    report.warn(where, f"{key!r}: step {rng[k]!r} is not above 0")
                line.options.append(f"{k}={text}")
            lo, hi = rng.get("min"), rng.get("max")
            if isinstance(lo, (int, float)) and isinstance(hi, (int, float)) and lo > hi:
                report.warn(where, f"{key!r}: min {lo!r} is above max {hi!r}; the widget will report the line")

    combo = spec.get("combobox")
    if combo is not None:
        values: list[str] = []
        if not isinstance(combo, list):
            report.warn(where, f"{key!r}: combobox {combo!r} is not a list; left out")
        else:
            for v in combo:
                text = number(v)
                if text is None:
                    report.warn(where, f"{key!r}: combobox value {v!r} is not a number; left out")
                elif text in values:
                    report.warn(where, f"{key!r}: combobox value {text} twice; written once")
                else:
                    values.append(text)
            if not combo:
                report.warn(where, f"{key!r}: combobox is empty; left out")
        if values:
            line.options.append("combo=" + ",".join(values))
    if line.options and rng is not None and combo:
        report.warn(where, f"{key!r}: both range and combobox; the widget offers the combo, red outside either")
    return line


def check_arrays(groups: list[Group], report: Report, fix: bool) -> None:
    """Element lines whose array names nearly match: probably one array mistyped."""
    whole = {ln.field for g in groups for ln in g.lines if not ELEMENT.match(ln.field)}
    bases: Counter[str] = Counter()
    indexes: defaultdict[str, list[int]] = defaultdict(list)
    for g in groups:
        for ln in g.lines:
            m = ELEMENT.match(ln.field)
            if m:
                bases[m["base"]] += 1
                indexes[m["base"]].append(int(m["index"]))

    # Group names that are nearly the same and never share an index: the elements
    # of one array, its name mistyped. (flap1[0] and flap2[0] share [0]: two arrays.)
    names = sorted(set(bases) | {w for w in whole if any(similar(w, b) for b in bases)})
    parent = {n: n for n in names}

    def root(n: str) -> str:
        while parent[n] != n:
            n = parent[n]
        return n

    for i, a in enumerate(names):
        for b in names[i + 1:]:
            if similar(a, b) and not set(indexes[a]) & set(indexes[b]):
                parent[root(b)] = root(a)
    by_root: defaultdict[str, set[str]] = defaultdict(set)
    for n in names:
        by_root[root(n)].add(n)
    clusters = list(by_root.values())

    renames: dict[str, str] = {}
    for c in clusters:
        if len(c) < 2:
            continue
        listed = ", ".join(sorted(c))
        # The name to keep: the whole array's own line, else the most used one.
        in_whole = [n for n in c if n in whole]
        ranked = sorted(c, key=lambda n: (-bases[n], n))
        keep = in_whole[0] if len(in_whole) == 1 else (ranked[0] if bases[ranked[0]] > bases[ranked[1]] else None)
        if keep is None:
            report.warn("arrays", f"{listed}: one array written differently? (no clear spelling to keep)")
            continue
        if fix:
            for n in c - {keep}:
                if n in bases:
                    renames[n] = keep
            report.warn("arrays", f"{listed}: written as {keep} (--fix-arrays)")
        else:
            report.warn("arrays", f"{listed}: one array written differently? Probably {keep} (--fix-arrays renames)")

    for base, idx in indexes.items():
        dupes = sorted(i for i, n in Counter(idx).items() if n > 1)
        if dupes:
            report.warn("arrays", f"{base}: index {', '.join(map(str, dupes))} more than once")

    for g in groups:
        for ln in g.lines:
            m = ELEMENT.match(ln.field)
            if m and m["base"] in renames:
                ln.notes.append(f"was: {ln.field}")
                ln.field = f"{renames[m['base']]}[{m['index']}]"


def similar(a: str, b: str) -> bool:
    if a == b:
        return False
    return difflib.SequenceMatcher(None, a.lower(), b.lower()).ratio() >= 0.8


def read_groups(data: dict, report: Report) -> list[Group]:
    filters = data.get("filters")
    for unknown in sorted(set(data) - {"filters"}):
        report.warn("top", f"unknown table {unknown!r} left out")
    if filters is None:
        report.warn("top", "no [[filters]] in the file")
        return []
    if not isinstance(filters, list):
        filters = [filters]
    groups: list[Group] = []
    seen: dict[str, str] = {}
    for i, f in enumerate(filters, start=1):
        where = f"filter #{i}"
        if not isinstance(f, dict):
            report.warn(where, "not a table; left out")
            continue
        for unknown in sorted(set(f) - GROUP_KEYS):
            report.warn(where, f"unknown key {unknown!r} left out")
        title = f.get("title")
        if not isinstance(title, str) or not title.strip():
            title = f"Group {i}"
            report.warn(where, f"no title; called {title!r}")
        title = safe_text(title, where, "title", report).replace("[", "(").replace("]", ")")
        where = f"[{title}]"
        group = Group(title)
        entries = f.get("filter", {})
        if not isinstance(entries, dict):
            report.warn(where, "filter is not a table; left out")
            entries = {}
        if not entries:
            report.warn(where, "no fields")
        for key, spec in entries.items():
            line = convert_entry(key, spec, where, report)
            if line.field in seen:
                report.warn(where, f"{line.field!r} is in {seen[line.field]} too; the widget shows it once (the first)")
            else:
                seen[line.field] = where
            group.lines.append(line)
        groups.append(group)
    return groups


def render(groups: list[Group], component: str, source: str) -> str:
    out = [f"# Pin list made from {source} by toml2pins.py.", "# Edit it freely: the TOML is no longer read.", ""]
    out += [f"@ {component}", ""]
    for g in groups:
        out.append(f"[{g.title}]")
        width = max((len(ln.field) for ln in g.lines if ln.name or ln.options), default=0)
        name_width = max((len(ln.name) for ln in g.lines if ln.name and ln.options), default=0)
        for ln in g.lines:
            out += [f"# {n}" for n in ln.notes]
            cols = [ln.field.ljust(width)]
            opts = " ".join(ln.options)
            if ln.name:
                cols.append(ln.name.ljust(name_width) if opts else ln.name)
                if opts:
                    cols.append(opts)
                elif looks_like_options(ln.name):
                    cols.append("")  # a third column keeps the name a name
            elif opts:
                cols.append(opts)
            out.append(" | ".join(cols).rstrip())
        out.append("")
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Convert a TOML filter file to a pin list file.")
    ap.add_argument("toml", help="the TOML file")
    ap.add_argument("--component", "-c", required=True,
                    help="the component of every field, '*' and '?' allowed (e.g. \"ExtU_ModelA_*_T\")")
    ap.add_argument("-o", "--output", help="the pin list file to write (default: print it)")
    ap.add_argument("--fix-arrays", action="store_true",
                    help="rename array elements whose array name is nearly the same as another's")
    ap.add_argument("--strict", action="store_true", help="exit with 1 when there is any warning")
    args = ap.parse_args(argv)

    comp = args.component.strip()
    if not comp or any(ch.isspace() or ch in "|." for ch in comp):
        ap.error("--component: one name, no spaces, '|' or '.' (a scoped name uses '::')")

    try:
        with open(args.toml, "rb") as f:
            data = tomllib.load(f)
    except OSError as e:
        print(f"toml2pins: can't read {args.toml}: {e.strerror}", file=sys.stderr)
        return 2
    except tomllib.TOMLDecodeError as e:
        print(f"toml2pins: {args.toml} is not valid TOML: {e}", file=sys.stderr)
        return 2

    report = Report()
    groups = read_groups(data, report)
    check_arrays(groups, report, args.fix_arrays)
    text = render(groups, comp, args.toml.replace("\\", "/").split("/")[-1])

    if args.output:
        # UTF-8 with Windows line ends is what Notepad writes; the widget reads either.
        with open(args.output, "w", encoding="utf-8", newline="") as f:
            f.write(text.replace("\n", "\r\n") if sys.platform == "win32" else text)
    else:
        if hasattr(sys.stdout, "reconfigure"):
            sys.stdout.reconfigure(encoding="utf-8")  # a Windows console isn't UTF-8 by itself
        sys.stdout.write(text)

    for w in report.warnings:
        print(f"warning: {w}", file=sys.stderr)
    lines = sum(len(g.lines) for g in groups)
    print(f"toml2pins: {len(groups)} groups, {lines} lines, {len(report.warnings)} warnings", file=sys.stderr)
    return 1 if args.strict and report.warnings else 0


if __name__ == "__main__":
    sys.exit(main())
