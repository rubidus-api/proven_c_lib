#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate the collation tables of proven_locale (RFC-0067) from CLDR and the UCD.

Usage: generate_collation_data.py UCD_DIR CLDR_COMMON_DIR ALLKEYS OUT_DIR [TESTS_DIR]

UCD_DIR holds UnicodeData.txt and PropList.txt; CLDR_COMMON_DIR is CLDR's common/ (uca/allkeys_CLDR.txt,
uca/FractionalUCA.txt, collation/*.xml); ALLKEYS is UCA's allkeys.txt of the same version, read for its
@implicitweights lines only. None of them is kept in this tree; the tables are, under the Unicode License
(THIRD_PARTY_NOTICES.md). OUT_DIR is the tree's locale/src; TESTS_DIR, when given, the tree's tests, for a sample
of CLDR's conformance files (tests/collation_conformance.h).

The root table is CLDR's root collation. A tailoring's rules are compiled here, not in the library: each
language's object holds the strings it changes and their collation elements over the root's.
"""
import os
import re
import sys
import xml.etree.ElementTree as ET

# --- A collation element, wide (the library's coll_ce_t): primary 32 bits, secondary 16, case 2, tertiary 13.
#     A root weight w is primary w << 16, secondary w << SEC_SHIFT, tertiary w << TER_SHIFT: the room between two
#     root weights is where a tailoring inserts its own.
SEC_SHIFT = 7
TER_SHIFT = 6
COMMON_SEC = 0x20 << SEC_SHIFT
COMMON_TER = 0x02 << TER_SHIFT
UPPER_TERTIARIES = {0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x1D}


def fail(msg):
    sys.exit("generate_collation_data: " + msg)


# ---------------------------------------------------------------------------------------------- the UCD

class Ucd:
    def __init__(self, d):
        self.ccc = {}
        self.decomp = {}
        self.nd_zeros = []
        self.assigned = set()
        ranges = {}
        with open(os.path.join(d, "UnicodeData.txt"), encoding="utf-8") as f:
            for line in f:
                x = line.rstrip("\n").split(";")
                cp = int(x[0], 16)
                if x[1].endswith(", First>"):
                    ranges[x[1][1:-8]] = cp
                    continue
                if x[1].endswith(", Last>"):
                    first = ranges[x[1][1:-7]]
                    self.assigned.update(range(first, cp + 1))
                    continue
                self.assigned.add(cp)
                if int(x[3]):
                    self.ccc[cp] = int(x[3])
                if x[5] and not x[5].startswith("<"):
                    self.decomp[cp] = [int(v, 16) for v in x[5].split()]
                if x[2] == "Nd" and int(x[6]) == 0:
                    self.nd_zeros.append(cp)
        self.unified = []
        with open(os.path.join(d, "PropList.txt"), encoding="utf-8") as f:
            for line in f:
                line = line.split("#")[0].strip()
                if not line:
                    continue
                r, prop = [v.strip() for v in line.split(";")]
                if prop == "Unified_Ideograph":
                    a, _, b = r.partition("..")
                    self.unified.append((int(a, 16), int(b or a, 16)))
        self.unified.sort()

    def nfd_cp(self, cp):
        if 0xAC00 <= cp <= 0xD7A3:
            s = cp - 0xAC00
            out = [0x1100 + s // 588, 0x1161 + (s % 588) // 28]
            if s % 28:
                out.append(0x11A7 + s % 28)
            return out
        if cp in self.decomp:
            out = []
            for c in self.decomp[cp]:
                out += self.nfd_cp(c)
            return out
        return [cp]

    def nfd(self, cps):
        out = []
        for cp in cps:
            out += self.nfd_cp(cp)
        # Canonical ordering: a stable sort of each run of non-starters by class.
        i = 0
        while i < len(out):
            if self.ccc.get(out[i], 0) == 0:
                i += 1
                continue
            j = i
            while j < len(out) and self.ccc.get(out[j], 0):
                j += 1
            out[i:j] = sorted(out[i:j], key=lambda c: self.ccc[c])
            i = j
        return out

    def is_unified(self, cp):
        for a, b in self.unified:
            if a <= cp <= b:
                return True
        return False


# --------------------------------------------------------------------------------------- the CLDR root

def read_implicit_ranges(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"@implicitweights\s+([0-9A-F]+)\.\.([0-9A-F]+);\s*([0-9A-F]+)", line)
            if m:
                out.append((int(m[1], 16), int(m[2], 16), int(m[3], 16)))
    if not out:
        fail("no @implicitweights in " + path)
    # The second weight counts from the first range of the same base (Tangut's supplement goes on from 17000).
    origin = {}
    for a, b, base in out:
        origin[base] = min(origin.get(base, a), a)
    return [(a, b, base, origin[base]) for a, b, base in out]


class Root:
    """allkeys_CLDR.txt: strings to (primary, secondary, tertiary) triples of 16, 9 and 5 bits."""

    def __init__(self, path, ucd, implicit_ranges):
        self.ucd = ucd
        self.implicit_ranges = implicit_ranges
        self.map = {}
        self.variable_max = 0
        self.variable_min = 0xFFFF
        with open(path, encoding="utf-8") as f:
            for line in f:
                line = line.split("#")[0].strip()
                if not line or line.startswith("@"):
                    continue
                k, v = line.split(";")
                key = tuple(int(c, 16) for c in k.split())
                ces = []
                for m in re.finditer(r"\[([.*])([0-9A-F]{4})\.([0-9A-F]{4})\.([0-9A-F]{4})\]", v):
                    p, s, t = int(m[2], 16), int(m[3], 16), int(m[4], 16)
                    if m[1] == "*":
                        self.variable_max = max(self.variable_max, p)
                        self.variable_min = min(self.variable_min, p)
                    if s > 0x1FF or t > 0x1F:
                        fail("a root weight does not fit: " + k)
                    ces.append((p, s, t))
                self.map[key] = ces
        self.contractions = {}
        for key in self.map:
            if len(key) > 1:
                self.contractions.setdefault(key[0], []).append(key)
        self.max_key = max(len(k) for k in self.map)

    def implicit(self, cp):
        """UCA 10.1.3: two 16-bit weights, as one wide primary."""
        for a, b, base, origin in self.implicit_ranges:
            if a <= cp <= b:
                return (base << 16) | ((cp - origin) | 0x8000)
        if self.ucd.is_unified(cp):
            base = 0xFB40 if (0x4E00 <= cp <= 0x9FFF or 0xF900 <= cp <= 0xFAFF) else 0xFB80
        else:
            base = 0xFBC0
        return ((base + (cp >> 15)) << 16) | ((cp & 0x7FFF) | 0x8000)


def wide(p, s, t):
    """A root triple as a wide CE (without case): (primary, secondary, tertiary)."""
    return (p << 16, s << SEC_SHIFT, t << TER_SHIFT)


def root_wide_ces(triples):
    """Root triples to wide CEs: an implicit pair [AAAA..][BBBB.0000.0000] is one primary."""
    out = []
    i = 0
    while i < len(triples):
        p, s, t = triples[i]
        if 0xFB00 <= p <= 0xFBFF and i + 1 < len(triples) and triples[i + 1][1] == 0 and triples[i + 1][2] == 0 \
                and triples[i + 1][0] >= 0x8000:
            out.append(((p << 16) | triples[i + 1][0], s << SEC_SHIFT, t << TER_SHIFT))
            i += 2
            continue
        out.append(wide(p, s, t))
        i += 1
    return out


# ----------------------------------------------------------------------------------------- rule syntax

class Rule:
    """One relation: `&reset` (strength None, before n) or `<`..`=` (strength 1..4, 5 for `=`)."""

    def __init__(self, strength, string, prefix=(), extension=(), before=0, special=None):
        self.strength = strength
        self.string = string
        self.prefix = prefix
        self.extension = extension
        self.before = before
        self.special = special

    def __repr__(self):
        return "Rule(%r,%r,%r,%r,%r,%r)" % (self.strength, self.string, self.prefix, self.extension, self.before,
                                           self.special)


SETTING_WORDS = ("reorder", "strength", "alternate", "backwards", "caseFirst", "caseLevel", "normalization",
                 "import", "suppressContractions", "optimize", "numericOrdering", "hiraganaQ", "maxVariable")


def parse_unicode_set(text):
    """A UnicodeSet of literal characters and ranges, `[abc-f]`: all that the CLDR rules use."""
    body = text[1:-1]
    out = []
    i = 0
    chars = list(body)
    lit = []
    while i < len(chars):
        c = chars[i]
        if c == "\\" and i + 1 < len(chars):
            if chars[i + 1] == "u":
                lit.append(chr(int(body[i + 2:i + 6], 16)))
                i += 6
                continue
            if chars[i + 1] == "U":
                lit.append(chr(int(body[i + 2:i + 10], 16)))
                i += 10
                continue
            lit.append(chars[i + 1])
            i += 2
            continue
        if c == "-" and lit and i + 1 < len(chars):
            lit.append("-")
            i += 1
            continue
        lit.append(c)
        i += 1
    i = 0
    while i < len(lit):
        if i + 2 < len(lit) and lit[i + 1] == "-":
            out += [chr(c) for c in range(ord(lit[i]), ord(lit[i + 2]) + 1)]
            i += 3
        else:
            out.append(lit[i])
            i += 1
    return [ord(c) for c in out if not c.isspace()]


PATTERN_WS = set("\t\n\x0b\x0c\r \x85\u200e\u200f\u2028\u2029")


def tokenize(text):
    """The rule string's tokens: ('set', words), ('op', '&' or '<'.. ), ('str', cps), ('special', name),
    ('before', n), ('|',), ('/',), ('*',), ('-',)."""
    toks = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c in PATTERN_WS:
            i += 1
            continue
        if c == "#":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if c == "[":
            depth = 0
            j = i
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == "[":
                    depth += 1
                elif text[j] == "]":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            body = text[i + 1:j].strip()
            word = body.split()[0] if body else ""
            if word == "before":
                toks.append(("before", int(body.split()[1])))
            elif word in ("first", "last"):
                toks.append(("special", body))
            elif word in SETTING_WORDS:
                toks.append(("set", body))
            else:
                fail("unknown bracket: [" + body + "]")
            i = j + 1
            continue
        if c == "&":
            toks.append(("op", "&"))
            i += 1
            continue
        if c in "<=":
            j = i
            while j < n and text[j] == c:
                j += 1
            op = text[i:j]
            if j < n and text[j] == "*":
                op += "*"
                j += 1
            toks.append(("op", op))
            i = j
            continue
        if c in "|/":
            toks.append((c,))
            i += 1
            continue
        if c == "-":
            toks.append(("-",))
            i += 1
            continue
        # A string: literal characters, quoted ones and escapes, up to an operator.
        cps = []
        while i < n:
            c = text[i]
            if c in PATTERN_WS or c in "&<=|/#[-":
                break
            if c == "'":
                j = text.index("'", i + 1)
                if j == i + 1:
                    cps.append(ord("'"))
                else:
                    q = text[i + 1:j]
                    cps += [ord(x) for x in decode_escapes(q)]
                i = j + 1
                continue
            if c == "\\":
                s, i = read_escape(text, i)
                cps.append(ord(s))
                continue
            cps.append(ord(c))
            i += 1
        toks.append(("str", cps))
    return toks


def read_escape(text, i):
    c = text[i + 1]
    if c == "u":
        return chr(int(text[i + 2:i + 6], 16)), i + 6
    if c == "U":
        return chr(int(text[i + 2:i + 10], 16)), i + 10
    if c == "x" and text[i + 2] == "{":
        j = text.index("}", i)
        return chr(int(text[i + 3:j], 16)), j + 1
    return c, i + 2


def decode_escapes(q):
    out = ""
    i = 0
    while i < len(q):
        if q[i] == "\\":
            s, i = read_escape(q, i)
            out += s
        else:
            out += q[i]
            i += 1
    return out


STRENGTH = {"<": 1, "<<": 2, "<<<": 3, "<<<<": 4, "=": 5}


def parse_rules(text):
    """(settings, rules): settings as (word, rest) pairs in order, rules as Rule objects."""
    toks = tokenize(text)
    settings = []
    rules = []
    i = 0
    while i < len(toks):
        t = toks[i]
        if t[0] == "set":
            word, _, rest = t[1].partition(" ")
            settings.append((word, rest.strip()))
            i += 1
            continue
        if t == ("op", "&"):
            i += 1
            before = 0
            if i < len(toks) and toks[i][0] == "before":
                before = toks[i][1]
                i += 1
            if toks[i][0] == "special":
                rules.append(Rule(None, (), before=before, special=toks[i][1]))
            elif toks[i][0] == "str":
                rules.append(Rule(None, tuple(toks[i][1]), before=before))
            else:
                fail("a reset without a string")
            i += 1
            continue
        if t[0] == "op":
            op = t[1]
            star = op.endswith("*")
            strength = STRENGTH[op.rstrip("*")]
            i += 1
            if star:
                cps = []
                while i < len(toks) and toks[i][0] in ("str", "-"):
                    if toks[i][0] == "-":
                        a, b = cps[-1], toks[i + 1][1][0]
                        cps += list(range(a + 1, b + 1)) + toks[i + 1][1][1:]
                        i += 2
                        continue
                    cps += toks[i][1]
                    i += 1
                for cp in cps:
                    rules.append(Rule(strength, (cp,)))
                continue
            prefix = ()
            ext = ()
            s = tuple(toks[i][1])
            i += 1
            if i < len(toks) and toks[i] == ("|",):
                prefix = s
                s = tuple(toks[i + 1][1])
                i += 2
            if i < len(toks) and toks[i] == ("/",):
                ext = tuple(toks[i + 1][1])
                i += 2
            rules.append(Rule(strength, s, prefix, ext))
            continue
        fail("unexpected token %r" % (t,))
    return settings, rules


# --------------------------------------------------------------------------------- CLDR's collation files

class Cldr:
    def __init__(self, common):
        self.dir = os.path.join(common, "collation")
        self.files = {}
        for name in os.listdir(self.dir):
            if not name.endswith(".xml"):
                continue
            root = ET.parse(os.path.join(self.dir, name)).getroot()
            loc = name[:-4]
            entry = {"default": None, "types": {}}
            for c in root.iter("collations"):
                d = c.find("defaultCollation")
                if d is not None:
                    entry["default"] = d.text.strip()
                # CLDR's short alternates (Chinese: the characters in common use) are what ICU builds, and so
                # what browsers sort by; they are taken where there is one.
                for col in c.findall("collation"):
                    alt = col.get("alt")
                    if alt and alt != "short":
                        continue
                    # As ICU builds: contributed or approved data only.
                    if col.get("draft") in ("unconfirmed", "provisional"):
                        continue
                    if not alt and col.get("type") in entry["types"]:
                        continue
                    cr = col.find("cr")
                    entry["types"][col.get("type")] = cr.text if cr is not None and cr.text else ""
            self.files[loc] = entry

    def parent(self, loc):
        return loc.rpartition("_")[0] if "_" in loc else ("root" if loc != "root" else None)

    def default_type(self, loc):
        while loc:
            d = self.files.get(loc, {}).get("default")
            if d:
                return d
            loc = self.parent(loc)
        return "standard"

    def rules(self, loc, typ):
        """The rules of a collation type of a locale, its imports expanded; None when there is none."""
        l = loc
        while l and l != "root":
            if typ in self.files.get(l, {}).get("types", {}):
                return self.expand(self.files[l]["types"][typ], l)
            l = self.parent(l)
        return None

    def expand(self, text, loc):
        def repl(m):
            arg = m.group(1).strip()
            if arg.startswith("und"):
                fail("import of the root's types: " + arg)
            lang, _, rest = arg.partition("-u-co-")
            lang = lang.replace("-", "_")
            typ = rest or self.default_type(lang)
            r = self.rules(lang, typ)
            if r is None:
                fail("import of a missing collation: " + arg)
            return "\n" + r + "\n"
        return re.sub(r"\[import ([^\]]+)\]", repl, text)




# -------------------------------------------------------------------------- strings to collation elements

def string_ces(cps, table, starts, ccc, implicit):
    """UCA S2 over NFD text: the longest contiguous match, then unblocked non-starters (discontiguous)."""
    cps = list(cps)
    out = []
    i = 0
    while i < len(cps):
        c = cps[i]
        key = (c,)
        for k in starts.get(c, ()):
            if len(k) > len(key) and tuple(cps[i:i + len(k)]) == k:
                key = k
        contiguous = len(key)
        j = i + contiguous
        if c in starts:
            skipped = 0
            while j < len(cps) and ccc.get(cps[j], 0):
                cc = ccc[cps[j]]
                if cc > skipped and key + (cps[j],) in table:
                    key = key + (cps[j],)
                    del cps[j]
                    continue
                skipped = max(skipped, cc)
                j += 1
        v = table.get(key)
        if v is None:
            v = implicit(c)
        out += v
        i += contiguous
    return out


class Overlay(dict):
    """A tailoring's strings over the root's: lookups fall through."""

    def __init__(self, base):
        super().__init__()
        self.base = base

    def get(self, k, d=None):
        if dict.__contains__(self, k):
            return dict.__getitem__(self, k)
        return self.base.get(k, d)

    def __contains__(self, k):
        return dict.__contains__(self, k) or k in self.base


# ------------------------------------------------------------------------------- the tailoring compiler

class Slot:
    """A weight at one level: fixed (the root's, `value` set) or inserted by a rule (valued at the end)."""
    __slots__ = ("value", "fixed", "low", "level", "child", "ctx", "nxt", "prv", "before")

    def __init__(self, level, value=None, low=None):
        self.level = level
        self.value = value
        self.fixed = value is not None
        self.low = low
        self.child = None
        self.ctx = ()
        self.nxt = self.prv = None
        self.before = False


class Level:
    """The weights at one level under one weight of the level above: the root's, and the gaps between them."""

    def __init__(self, depth, fixed_values, next_global, prev_global, ignorable=False):
        self.depth = depth
        self.ignorable = ignorable
        self.fixed = {}
        self.gaps = {}
        self.values = sorted(fixed_values)
        self.next_global = next_global
        self.prev_global = prev_global

    def fixed_slot(self, v):
        s = self.fixed.get(v)
        if s is None:
            s = self.fixed[v] = Slot(self, v)
            if v not in self.values:
                import bisect
                bisect.insort(self.values, v)
        return s

    def next_value(self, v):
        import bisect
        k = bisect.bisect_right(self.values, v)
        n = self.values[k] if k < len(self.values) else None
        g = self.next_global(v)
        if n is None:
            return g
        return min(n, g) if g is not None else n

    def prev_value(self, v):
        import bisect
        k = bisect.bisect_left(self.values, v)
        p = self.values[k - 1] if k > 0 else None
        g = self.prev_global(v)
        if p is None:
            return g
        return max(p, g) if g is not None else p

    def gap(self, low):
        """A gap's list: a ring with a head that is no weight."""
        h = self.gaps.get(low)
        if h is None:
            h = self.gaps[low] = Slot(self, None, low)
            h.nxt = h.prv = h
        return h

    @staticmethod
    def link_after(at, new):
        new.prv, new.nxt = at, at.nxt
        at.nxt.prv = new
        at.nxt = new

    def insert_after(self, slot):
        if slot.fixed:
            at = self.gap(slot.value)
            new = Slot(self, None, slot.value)
        else:
            at = slot
            new = Slot(self, None, slot.low)
            new.before = slot.before
        self.link_after(at, new)
        return new

    def insert_before(self, slot):
        if slot.fixed:
            low = self.prev_value(slot.value)
            if low is None:
                fail("nothing before a weight")
            h = self.gap(low)
            new = Slot(self, None, low)
            self.link_after(h.prv, new)
            new.before = True
        else:
            new = Slot(self, None, slot.low)
            self.link_after(slot.prv, new)
            new.before = slot.before
        return new

    def inserted(self):
        for h in self.gaps.values():
            x = h.nxt
            while x is not h:
                yield x
                x = x.nxt

    def assign(self, name):
        """Weights for the inserted ones, in order. Those inserted after reset strings whose leading CEs (the
        context) cannot end the same string share weights: such weights are never compared, as the
        primaries before them differ (Korean: the hanja of each syllable)."""
        def conflict(a, b):
            n = min(len(a), len(b))
            return n == 0 or a[len(a) - n:] == b[len(b) - n:]
        for low, h in self.gaps.items():
            lst = []
            x = h.nxt
            while x is not h:
                lst.append(x)
                x = x.nxt
            high = self.next_value(low)
            if high is None:
                high = (1 << 32) if self.depth == 0 else (1 << 16 if self.depth == 1 else 1 << 13)
            # Contexts that may meet share one sequence, in the list's order; the others start again.
            groups = {}
            for s in lst:
                groups.setdefault(s.ctx, []).append(s)
            ctxs = list(groups)
            comp = {c: c for c in ctxs}

            def find(c):
                while comp[c] != c:
                    comp[c] = comp[comp[c]]
                    c = comp[c]
                return c
            for i, a in enumerate(ctxs):
                for b in ctxs[i + 1:]:
                    if conflict(a, b):
                        comp[find(a)] = find(b)
            runs = {}
            for s in lst:
                runs.setdefault(find(s.ctx), []).append(s)
            # Those put after the lower weight take the bottom of the gap, those put before the upper one its
            # top: each stays with its neighbour, and so in its script group (RFC-0067, reordering). After the
            # completely ignorable weight a tertiary goes above every other one, as in CLDR's root.
            bottom = low
            if self.depth == 2 and low == 0 and self.ignorable:
                bottom, high = 0x1F << TER_SHIFT, 0x20 << TER_SHIFT
            for members in runs.values():
                lo = [s for s in members if not s.before]
                hi = [s for s in members if s.before]
                first_hi = high - len(hi)
                if bottom + len(lo) >= first_hi or (lo and bottom + 1 <= low):
                    fail("%s: %d weights do not fit between %#x and %#x" % (name, len(members), low, high))
                for k, s in enumerate(lo):
                    s.value = bottom + 1 + k
                for k, s in enumerate(hi):
                    s.value = first_hi + k


class Compiler:
    def __init__(self, ucd, root, frac_specials):
        self.ucd = ucd
        self.root = root
        self.wmap = {k: root_wide_ces(v) for k, v in root.map.items()}
        self.starts = {}
        for k in self.wmap:
            if len(k) > 1:
                self.starts.setdefault(k[0], []).append(k)
        self.secs_by_p = {}
        self.ters_by_ps = {}
        all_p = set()
        all_s = set()
        all_t = set()
        for ces in self.wmap.values():
            for p, s, t in ces:
                all_p.add(p)
                all_s.add(s)
                all_t.add(t)
                self.secs_by_p.setdefault(p, set()).add(s)
                self.ters_by_ps.setdefault((p, s), set()).add(t)
        self.all_p = sorted(all_p)
        self.all_s = sorted(all_s)
        self.all_t = sorted(all_t)
        # Implicit primaries in use: those of the UCA ranges, and of Unified_Ideograph code points.
        imp = set()
        for a, b, base, _ in root.implicit_ranges:
            imp.add(root.implicit(a))
            imp.add(root.implicit(b))
        for a, b in ucd.unified:
            imp.add(root.implicit(a))
            imp.add(root.implicit(b))
        imp.add(0xFBC0 << 16 | 0x8000)
        self.imp_bounds = sorted(imp)
        self.specials = frac_specials
        self.variable_top = (root.variable_max << 16) | 0xFFFF

    def implicit_ce(self, cp):
        return [(self.root.implicit(cp), COMMON_SEC, COMMON_TER)]

    def root_ces(self, cps):
        return string_ces(self.ucd.nfd(cps), self.wmap, self.starts, self.ucd.ccc, self.implicit_ce)

    def next_primary(self, v):
        import bisect
        cands = []
        k = bisect.bisect_right(self.all_p, v)
        if k < len(self.all_p):
            cands.append(self.all_p[k])
        k = bisect.bisect_right(self.imp_bounds, v)
        if k < len(self.imp_bounds):
            cands.append(self.imp_bounds[k])
        return min(cands) if cands else None

    def prev_primary(self, v):
        import bisect
        cands = []
        k = bisect.bisect_left(self.all_p, v)
        if k > 0:
            cands.append(self.all_p[k - 1])
        k = bisect.bisect_left(self.imp_bounds, v)
        if k > 0:
            cands.append(self.imp_bounds[k - 1])
        return max(cands) if cands else None

    def special_ce(self, name):
        if name in ("first tertiary ignorable", "last tertiary ignorable"):
            return (0, 0, 0)
        if name in ("first secondary ignorable", "last secondary ignorable"):
            # None in the root: CLDR constructs one, above every tertiary of the others (FractionalUCA).
            return (0, 0, 0x20 << TER_SHIFT)
        cp = self.specials.get(name)
        if cp is None:
            fail("no position for [" + name + "]")
        return self.root_ces([cp])[0]

    def compile(self, text, name):
        settings, rules = parse_rules(text)
        t = Tailoring(self, name, settings)
        t.run(rules)
        return t


def glob_next(values):
    import bisect

    def nxt(v):
        k = bisect.bisect_right(values, v)
        return values[k] if k < len(values) else None

    def prv(v):
        k = bisect.bisect_left(values, v)
        return values[k - 1] if k > 0 else None
    return nxt, prv


class Tailoring:
    def __init__(self, comp, name, settings):
        self.c = comp
        self.name = name
        self.settings = settings
        self.strings = Overlay(comp.wmap)   # key -> CEs as slot triples (tailored) or wide triples (root)
        self.tailored = {}                   # (prefix, key) -> slot CEs
        self.reset_of = {}                   # key -> the reset's NFD string, for the Korean form
        self.order = []
        self.starts = {k: list(v) for k, v in comp.starts.items()}
        self.plevel = Level(0, [], comp.next_primary, comp.prev_primary)
        sn, sp = glob_next(comp.all_s)
        tn, tp = glob_next(comp.all_t)
        self.sec_glob = (sn, sp)
        self.ter_glob = (tn, tp)

    # A root wide CE as slots.
    def slots(self, ce):
        if isinstance(ce[0], Slot):
            return ce
        p, s, t = ce
        P = self.plevel.fixed_slot(p)
        if P.child is None:
            P.child = Level(1, self.c.secs_by_p.get(p, {COMMON_SEC} if p else set()), *self.sec_glob)
        S = P.child.fixed_slot(s)
        if S.child is None:
            S.child = Level(2, self.c.ters_by_ps.get((p, s), {COMMON_TER} if s else set()), *self.ter_glob,
                            ignorable=(p == 0 and s == 0))
        T = S.child.fixed_slot(t)
        return (P, S, T)

    def ces_of(self, cps):
        nfd = self.c.ucd.nfd(cps)
        raw = string_ces(nfd, self.strings, self.starts, self.c.ucd.ccc, self.c.implicit_ce)
        return [self.slots(ce) for ce in raw]

    @staticmethod
    def strength_of(ce):
        P, S, T = ce
        if P.value != 0 or not P.fixed:
            return 1
        if S.value != 0 or not S.fixed:
            return 2
        if T.value != 0 or not T.fixed:
            return 3
        return 5

    def new_child(self, slot, depth):
        if slot.child is None:
            if depth == 1:
                slot.child = Level(1, {COMMON_SEC}, *self.sec_glob)
            else:
                slot.child = Level(2, {COMMON_TER}, *self.ter_glob)
        return slot.child

    def run(self, rules):
        pos = None
        before = 0
        reset_str = None
        for r in rules:
            if r.strength is None:
                if r.special:
                    pos = [self.slots(self.c.special_ce(r.special))]
                    reset_str = None
                else:
                    pos = self.ces_of(r.string)
                    reset_str = tuple(r.string)
                before = r.before
                continue
            k = r.strength
            ces = list(pos)
            if k <= 3:
                while ces and self.strength_of(ces[-1]) > k:
                    ces.pop()
                if not ces:
                    ces = [self.slots((0, 0, 0))]
                P, S, T = ces[-1]
                if before:
                    if before != k:
                        fail("%s: [before %d] then a relation of strength %d" % (self.name, before, k))
                    if k == 1:
                        P = self.plevel.insert_before(P)
                    elif k == 2:
                        S = P.child.insert_before(S) if P.child else fail("no secondary level")
                    else:
                        T = S.child.insert_before(T)
                    before = 0
                else:
                    if k == 1:
                        P = self.plevel.insert_after(P)
                    elif k == 2:
                        S = self.new_child(P, 1).insert_after(S)
                    else:
                        T = self.new_child(S, 2).insert_after(T)
                if k == 1:
                    S = self.new_child(P, 1).fixed_slot(COMMON_SEC)
                if k <= 2:
                    T = self.new_child(S, 2).fixed_slot(COMMON_TER)
                ctx = tuple(id(x) for ce in ces[:-1] for x in ce)
                for x in (P, S, T):
                    if not x.fixed and not x.ctx:
                        x.ctx = ctx
                ces[-1] = (P, S, T)
            pos = ces
            key = tuple(self.c.ucd.nfd(r.string))
            out = list(ces)
            if r.extension:
                out += self.ces_of(r.extension)
            pref = tuple(self.c.ucd.nfd(r.prefix))
            self.tailored[(pref, key)] = out
            self.order.append((pref, key))
            if not pref:
                dict.__setitem__(self.strings, key, out)
                if len(key) > 1:
                    lst = self.starts.setdefault(key[0], [])
                    if key not in lst:
                        lst.append(key)
                if reset_str is not None and k == 2:
                    self.reset_of[key] = reset_str
                else:
                    self.reset_of.pop(key, None)

    def assign(self):
        self.plevel.assign(self.name + " primary")
        for P in list(self.plevel.fixed.values()) + list(self.plevel.inserted()):
            if P.child:
                P.child.assign(self.name + " secondary")
                for S in list(P.child.fixed.values()) + list(P.child.inserted()):
                    if S.child:
                        S.child.assign(self.name + " tertiary")


# ------------------------------------------------------------------- FractionalUCA: positions and groups

def read_fractional(path):
    """The named positions ([last regular] ...: their code point) and the script groups by primary lead byte."""
    specials = {}
    groups = []          # (lead byte, label)
    first_lead = {}      # code point -> its first primary's lead byte
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"\[((?:first|last) [a-z ]+?) \[.*\]\]\s*#\s*(?:U\+([0-9A-F]+))?", line)
            if m:
                if m[2]:
                    specials[m[1]] = int(m[2], 16)
                continue
            m = re.match(r"\[top_byte\s+([0-9A-F]{2})\s+(.*?)\s*\]", line)
            if m:
                groups.append((int(m[1], 16), " ".join(w for w in m[2].split() if w != "COMPRESS")))
                continue
            m = re.match(r"([0-9A-F]{4,6});\s*\[([0-9A-F]{2})[ ,]", line)
            if m:
                first_lead[int(m[1], 16)] = int(m[2], 16)
    return specials, groups, first_lead


SPECIAL_GROUPS = {"space", "punct", "symbol", "currency", "digit"}


class Groups:
    """The root's reordering groups as ranges of wide primaries, in the root's order."""

    def __init__(self, comp, groups, first_lead, last_regular):
        lead_label = dict(groups)
        by_p = {}
        for key, ces in comp.wmap.items():
            if len(key) != 1 or not ces or ces[0][0] == 0 or key[0] not in first_lead:
                continue
            label = lead_label.get(first_lead[key[0]])
            p = ces[0][0]
            if p >= 0xFB000000:
                continue
            by_p.setdefault(p, set()).add(label)
        runs = []       # [label, first wide primary]
        for p in sorted(by_p):
            labels = by_p[p]
            if len(labels) != 1:
                fail("a primary in two groups: %#x %r" % (p, labels))
            label = labels.pop()
            if not runs or runs[-1][0] != label:
                if any(r[0] == label for r in runs):
                    fail("group %s is not one run" % label)
                # A group begins half way below its first primary: what a tailoring puts just before that
                # primary goes with it, what it puts after the one before stays behind.
                runs.append([label, p - 0x8000 if runs else p])
        # The implicit tiers: Tangut ... Seal, then Han (and the unassigned).
        runs.append(["Tang Nshu Kits Jurc Seal", 0xFB000000])
        runs.append(["Hani Hans Hant", last_regular + 1])
        self.trailing = 0xFFFD0000
        self.runs = runs
        self.letters_start = None
        for k, (label, p) in enumerate(runs):
            if label.split()[0] not in ("SPACE", "SYMBOL", "DIGIT", "TERMINATOR", "LEVEL-SEPARATOR",
                                         "FIELD-SEPARATOR", "PUNCTUATION", "CURRENCY") \
                    and not label.startswith("REORDER_RESERVED"):
                self.letters_start = k
                break

    def ranges(self):
        out = []
        for k, (label, p) in enumerate(self.runs):
            end = self.runs[k + 1][1] - 1 if k + 1 < len(self.runs) else self.trailing - 1
            out.append((label, p, end))
        return out

    def reorder(self, codes):
        """(old first, old last, new first) for every letter group, as [reorder codes] puts them."""
        rs = self.ranges()
        front = rs[:self.letters_start]
        letters = rs[self.letters_start:]
        listed = []
        after_others = []
        seen_others = False
        for code in codes:
            if code.lower() in SPECIAL_GROUPS:
                fail("reordering of a special group: " + code)
            if code in ("others", "Zzzz"):
                seen_others = True
                continue
            if code in ("Hira", "Kana", "Hrkt"):
                code = "Kana"
            hit = [g for g in letters if code in g[0].split() or (code == "Kana" and "Hira" in g[0].split())]
            if not hit:
                fail("no group for " + code)
            g = hit[0]
            if g in listed or g in after_others:
                continue
            (after_others if seen_others else listed).append(g)
        rest = [g for g in letters if g not in listed and g not in after_others]
        order = listed + rest + after_others
        out = []
        at = letters[0][1]
        for label, a, b in order:
            out.append((a, b, at))
            at += b - a + 1
        if at != rs[-1][2] + 1:
            fail("reordering does not cover the letters")
        return sorted(o for o in out if o[0] != o[2])


# ------------------------------------------------------------------------------------- which tailorings

def tailorings(cldr):
    """(tag, rules) of each locale whose default collation is its own: a file that sets it, or a script or
    region whose default type differs from its parent's. Tags use '_' (sr_Latn)."""
    out = []
    for loc in sorted(cldr.files):
        if loc == "root":
            continue
        typ = cldr.default_type(loc)
        own = typ in cldr.files[loc]["types"]
        parent = cldr.parent(loc)
        inherited_differs = parent and parent != "root" and cldr.default_type(parent) != typ
        if not own and not inherited_differs:
            continue
        text = cldr.rules(loc, typ)
        if text is None or not parse_rules(text)[1] and not [s for s in parse_rules(text)[0]
                                                              if s[0] not in ("normalization", "optimize")]:
            continue
        out.append((loc, typ, text))
    return out


def load(argv):
    ucd_dir, common, allkeys = argv[1], argv[2], argv[3]
    ucd = Ucd(ucd_dir)
    root = Root(os.path.join(common, "uca", "allkeys_CLDR.txt"), ucd, read_implicit_ranges(allkeys))
    specials, groups, first_lead = read_fractional(os.path.join(common, "uca", "FractionalUCA.txt"))
    comp = Compiler(ucd, root, specials)
    last_regular = comp.special_ce("last regular")[0]
    grp = Groups(comp, groups, first_lead, last_regular)
    return ucd, root, comp, grp, Cldr(common)


# ------------------------------------------------------------------------------------------ the C tables

K_EXP_COMPACT, K_EXP_WIDE, K_CONTRACT, K_PREFIX, K_IMPLICIT, K_PRIMARY, K_HANGUL2 = range(7)
SPECIAL = 0x80000000


def special(kind, payload):
    if payload >= 1 << 27:
        fail("a payload does not fit")
    return SPECIAL | kind << 27 | payload


def compact_ces(triples):
    """Root triples as the library's 32-bit form; None when one does not fit. An implicit pair's first half
    carries bit 30."""
    out = []
    i = 0
    while i < len(triples):
        p, s, t = triples[i]
        if p > 0xFFFF or s > 0x1FF or t > 0x1F:
            return None
        w = p << 14 | s << 5 | t
        if 0xFB00 <= p <= 0xFBFF and i + 1 < len(triples) and triples[i + 1][1:] == (0, 0) and triples[i + 1][0] >= 0x8000:
            out.append(w | 1 << 30)
            out.append(triples[i + 1][0] << 14)
            i += 2
            continue
        out.append(w)
        i += 1
    return out


def wide_to_triples(ces):
    """Wide CEs (p, s, t, case) as root triples, when they are exactly root weights with the root's case."""
    out = []
    for p, s, t, c in ces:
        if s % (1 << SEC_SHIFT) or t % (1 << TER_SHIFT):
            return None
        s5, t5 = s >> SEC_SHIFT, t >> TER_SHIFT
        if c != (2 if p and t5 in UPPER_TERTIARIES else 0):
            return None
        if p & 0xFFFF:
            if p >> 16 < 0xFB00 or p >> 16 > 0xFBFF or (p & 0xFFFF) < 0x8000:
                return None
            out.append((p >> 16, s5, t5))
            out.append((p & 0xFFFF, 0, 0))
        else:
            out.append((p >> 16, s5, t5))
    return out


class Pools:
    def __init__(self):
        self.compact = []
        self.wide = []
        self.data = []
        self._c = {}
        self._w = {}

    def compact_value(self, words):
        if len(words) == 1 and not words[0] >> 30:
            return words[0]
        k = tuple(words)
        if k not in self._c:
            self._c[k] = len(self.compact)
            self.compact += words
        if len(words) > 255 or self._c[k] >= 1 << 19:
            fail("an expansion does not fit")
        return special(K_EXP_COMPACT, self._c[k] << 8 | len(words))

    def wide_value(self, ces):
        k = tuple(ces)
        if k not in self._w:
            self._w[k] = len(self.wide)
            self.wide += ces
        if len(ces) > 255 or self._w[k] >= 1 << 19:
            fail("an expansion does not fit")
        return special(K_EXP_WIDE, self._w[k] << 8 | len(ces))


def c_array(name, ctype, values, per_line=12, fmt="0x%x"):
    lines = ["static const %s %s[%d] = {" % (ctype, name, max(len(values), 1))]
    vals = list(values) or [0]
    for k in range(0, len(vals), per_line):
        lines.append("    " + ", ".join(fmt % v for v in vals[k:k + per_line]) + ",")
    lines.append("};")
    return "\n".join(lines) + "\n"


def trie(values, leaf_bits=6, mid_bits=6):
    """A three-level table over 0..0x10FFFF: top by cp >> 12, mid blocks, leaf blocks; blocks shared."""
    leaf_n = 1 << leaf_bits
    mid_n = 1 << mid_bits
    leaves = []
    leaf_ix = {}
    mids = []
    mid_ix = {}
    top = []
    for hi in range(0x110000 >> (leaf_bits + mid_bits)):
        mid = []
        for m in range(mid_n):
            base = (hi << (leaf_bits + mid_bits)) | (m << leaf_bits)
            block = tuple(values(base + k) for k in range(leaf_n))
            if block not in leaf_ix:
                leaf_ix[block] = len(leaves)
                leaves.append(block)
            mid.append(leaf_ix[block])
        mid = tuple(mid)
        if mid not in mid_ix:
            mid_ix[mid] = len(mids)
            mids.append(mid)
        top.append(mid_ix[mid])
    return top, [x for m in mids for x in m], [x for b in leaves for x in b]


def ranges_of(cps):
    out = []
    for cp in sorted(cps):
        if out and out[-1][1] == cp - 1:
            out[-1][1] = cp
        else:
            out.append([cp, cp])
    return out


SPDX = "/* SPDX-License-Identifier: MIT AND Unicode-3.0 */\n"


def emit_root(comp, root, ucd, groups, tags, parents, out_path):
    pools = Pools()
    decomposed = set(ucd.decomp) | set(range(0xAC00, 0xD7A4))
    starts = {}
    for k in root.map:
        # The root also lists the canonically equivalent spellings of its contractions; the library
        # normalizes first, so only the NFD ones can match.
        if len(k) > 1 and tuple(ucd.nfd(k)) == k:
            starts.setdefault(k[0], []).append(k)
    values = {}
    for key, triples in root.map.items():
        if len(key) != 1 or key[0] in decomposed:
            continue
        words = compact_ces(triples)
        if words is None:
            fail("a root CE does not fit")
        values[key[0]] = pools.compact_value(words)
    max_suffix = 0
    for c, keys in sorted(starts.items()):
        if c in decomposed:
            fail("a contraction starts with a decomposable character")
        default = values.get(c, special(K_IMPLICIT, 0))
        at = len(pools.data)
        pools.data += [default, len(keys)]
        for k in sorted(keys):
            pools.data += [len(k) - 1] + list(k[1:]) + [pools.compact_value(compact_ces(root.map[k]))]
            max_suffix = max(max_suffix, len(k) - 1)
        values[c] = special(K_CONTRACT, at)
    implicit = special(K_IMPLICIT, 0)
    top, mid, leaf = trie(lambda cp: values.get(cp, implicit))
    # A block of one CE a character whose words step evenly (a script's letters in code point order) is kept
    # as its first word and its step: the mid entry's bit 15.
    blocks = [leaf[i:i + 64] for i in range(0, len(leaf), 64)]
    linear = []
    new_index = {}
    kept = []
    for k, b in enumerate(blocks):
        d = b[1] - b[0]
        if all(not v >> 31 for v in b) and d >= 0 and all(b[i + 1] - b[i] == d for i in range(63)):
            new_index[k] = 0x8000 | len(linear) // 2
            linear += [b[0], d]
        else:
            new_index[k] = len(kept)
            kept.append(b)
    if len(linear) // 2 >= 0x8000 or len(kept) >= 0x8000:
        fail("too many blocks")
    mid = [new_index[m] for m in mid]
    leaf = [v for b in kept for v in b]
    ctop, cmid, cleaf = trie(lambda cp: ucd.ccc.get(cp, 0))
    # Canonical decompositions, full, Hangul's excepted (computed).
    dkeys = sorted(ucd.decomp)
    dvals = []
    dpool = []
    for cp in dkeys:
        d = ucd.nfd_cp(cp)
        if len(d) > 7:
            fail("a decomposition longer than 7")
        dvals.append(len(dpool) << 3 | len(d))
        dpool += d
    # Code points the byte-prefix skip must not stop before: non-starters, what decomposes to one first,
    # the later characters of contractions, and starters that weigh nothing at the first level.
    unsafe = set(ucd.ccc)
    for cp, d in ucd.decomp.items():
        if ucd.ccc.get(ucd.nfd_cp(cp)[0], 0):
            unsafe.add(cp)
    for k in root.map:
        unsafe.update(k[1:])
    for key, triples in root.map.items():
        if len(key) == 1 and triples and triples[0][0] == 0 and (triples[0][1] or triples[0][2]):
            unsafe.add(key[0])
    unsafe_r = ranges_of(unsafe)
    digit0 = root.map[(0x30,)][0][0] << 16
    max_exp = max(len(compact_ces(v)) for v in root.map.values())
    for j in list(range(0x1100, 0x1113)) + list(range(0x1161, 0x1176)) + list(range(0x11A8, 0x11C3)):
        v = values.get(j)
        if v is None or v & SPECIAL:
            fail("a modern jamo is not one CE: %04X" % j)
    with open(out_path, "w", encoding="ascii", newline="\n") as f:
        f.write(SPDX)
        f.write("/* Generated by scripts/generate_collation_data.py from CLDR %s's root collation (allkeys_CLDR.txt,\n"
                " * FractionalUCA.txt) and UCD %s (UnicodeData.txt, PropList.txt). Do not edit. */\n\n" % (CLDR_VERSION, UCD_VERSION))
        f.write("#define COLL_ROOT_VARIABLE_FIRST 0x%xu\n" % (root.variable_min << 16))
        f.write("#define COLL_ROOT_VARIABLE_TOP 0x%xu\n" % comp.variable_top)
        f.write("#define COLL_ROOT_DIGIT_PRIMARY 0x%xu\n" % digit0)
        f.write("#define COLL_ROOT_MAX_SUFFIX %d\n" % max_suffix)
        f.write("#define COLL_ROOT_MAX_EXPANSION %d\n\n" % max_exp)
        f.write(c_array("coll_root_top", "proven_u16", top))
        f.write(c_array("coll_root_mid", "proven_u16", mid))
        f.write(c_array("coll_root_leaf", "proven_u32", leaf, 8))
        f.write(c_array("coll_root_linear", "proven_u32", linear, 8))
        f.write(c_array("coll_root_compact", "proven_u32", pools.compact, 8))
        f.write(c_array("coll_root_data", "proven_u32", pools.data, 8))
        f.write(c_array("coll_ccc_top", "proven_u8", ctop))
        f.write(c_array("coll_ccc_mid", "proven_u16", cmid))
        f.write(c_array("coll_ccc_leaf", "proven_u8", cleaf, 16))
        f.write(c_array("coll_decomp_keys", "proven_u32", dkeys, 10))
        f.write(c_array("coll_decomp_values", "proven_u16", dvals))
        f.write(c_array("coll_decomp_pool", "proven_u32", dpool, 10))
        f.write(c_array("coll_unsafe", "proven_u32", [x for r in unsafe_r for x in r], 10))
        f.write(c_array("coll_nd_zeros", "proven_u32", sorted(ucd.nd_zeros), 10))
        f.write(c_array("coll_implicit", "proven_u32", [x for r in root.implicit_ranges for x in r], 8))
        f.write(c_array("coll_unified", "proven_u32", [x for r in ucd.unified for x in r], 10))
        f.write("static const char coll_tags[] =\n")
        line = "    \""
        for t in tags:
            if len(line) + len(t) > 110:
                f.write(line + "\"\n")
                line = "    \""
            line += t + " "
        f.write(line + "\";\n")
        f.write("static const char coll_parents[] = \"%s\";\n" % " ".join("%s=%s" % kv for kv in parents))
    sizes = {"top": 2 * len(top), "mid": 2 * len(mid), "leaf": 4 * len(leaf) + 4 * len(linear), "compact": 4 * len(pools.compact),
             "data": 4 * len(pools.data), "ccc": len(ctop) + 2 * len(cmid) + len(cleaf),
             "decomp": 6 * len(dkeys) + 4 * len(dpool), "unsafe": 8 * len(unsafe_r)}
    return sizes


def case_bits(comp, cps):
    """Per CE of a tailored string with a primary: the case of the string's root CEs (ICU's rule)."""
    rc = comp.root_ces(list(cps))
    cases = []
    for p, s, t in rc:
        if p:
            cases.append(2 if (t >> TER_SHIFT) in UPPER_TERTIARIES else 0)
    if not cases:
        return [], 0
    if all(c == 2 for c in cases):
        summary = 2
    elif all(c == 0 for c in cases):
        summary = 0
    else:
        summary = 1
    return cases, summary


def emit_tailoring(comp, grp, t, tag, out_path):
    t.assign()
    ucd = comp.ucd
    pools = Pools()
    settings = 0
    reorder = []
    suppressed = set()
    for word, rest in t.settings:
        if word == "backwards":
            if rest != "2":
                fail("backwards " + rest)
            settings |= 1
        elif word == "caseLevel":
            if rest == "on":
                settings |= 2
        elif word == "alternate":
            if rest == "shifted":
                settings |= 4
        elif word == "caseFirst":
            settings |= {"off": 0, "lower": 1, "upper": 2}[rest] << 3
        elif word == "reorder":
            reorder = grp.reorder(rest.split())
        elif word == "suppressContractions":
            suppressed = set(parse_unicode_set(rest))
        elif word in ("normalization", "optimize", "strength"):
            pass
        else:
            fail("setting " + word)

    def wide_list(key, slot_ces):
        cases, summary = case_bits(comp, key)
        out = []
        prim = 0
        for P, S, T in slot_ces:
            p, s, tt = P.value, S.value, T.value
            if p:
                c = cases[prim] if len(cases) == sum(1 for x in slot_ces if x[0].value) else summary
                prim += 1
            else:
                c = 0
            out.append((p, s, tt, c))
        return out

    # Every tailored string, as wide CEs.
    entries = {}
    for (pref, key) in t.order:
        entries[(pref, key)] = wide_list(key, t.tailored[(pref, key)])
    # The base for one-CE primaries: the gap that holds the most.
    inserted = [ces[0][0] for ces in entries.values() if len(ces) == 1 and ces[0][1:] == (COMMON_SEC, COMMON_TER, 0)]
    base = min(inserted) if inserted else 0
    if inserted:
        top = max(inserted)
        if top - base >= 1 << 27:
            # Take the densest window.
            inserted.sort()
            best = (0, base)
            j = 0
            for k in range(len(inserted)):
                while inserted[k] - inserted[j] >= 1 << 27:
                    j += 1
                if k - j + 1 > best[0]:
                    best = (k - j + 1, inserted[j])
            base = best[1]

    def value_of(key, ces):
        if len(ces) == 1:
            p, s, tt, c = ces[0]
            if s == COMMON_SEC and tt == COMMON_TER and c == 0 and base <= p < base + (1 << 27) and p & 0xFFFF:
                return special(K_PRIMARY, p - base)
        if len(key) == 1 and key in t.reset_of:
            r = t.reset_of[key]
            if len(r) == 1 and 0xAC00 <= r[0] <= 0xD7A3:
                rc = [w + (0,) for w in comp.root_ces(list(r))]
                if len(rc) == len(ces) and rc[:-1] == ces[:-1] and rc[-1][1] == COMMON_SEC:
                    p, s, tt, c = ces[-1]
                    k = s - COMMON_SEC
                    if (p, tt, c) == (rc[-1][0], rc[-1][2], rc[-1][3]) and 0 < k < 128:
                        return special(K_HANGUL2, (r[0] - 0xAC00) << 7 | k)
        tri = wide_to_triples(ces)
        if tri is not None:
            words = compact_ces(tri)
            if words is not None:
                return pools.compact_value(words)
        return pools.wide_value([p << 32 | s << 16 | c << 13 | tt for p, s, tt, c in ces])

    by_first = {}
    for (pref, key) in entries:
        by_first.setdefault(key[0], []).append((pref, key))
    root_starts = comp.starts
    for c in suppressed:
        by_first.setdefault(c, [])
    keys = sorted(by_first)
    values = []
    unsafe = set()
    max_suffix = 0
    max_exp = 0

    def block(default, conts):
        nonlocal max_suffix
        if not conts:
            return default
        at = len(pools.data)
        pools.data += [default, len(conts)]
        for k in sorted(conts):
            pools.data += [len(k) - 1] + list(k[1:]) + [conts[k]]
            max_suffix = max(max_suffix, len(k) - 1)
        return special(K_CONTRACT, at)

    for c in keys:
        # Per preceding context (none: ()), the character's own value and its contractions; a context
        # takes the context-free contractions it does not set itself.
        groups = {(): {}}
        for pref, key in by_first[c]:
            groups.setdefault(pref, {})[key] = value_of(key, entries[(pref, key)])
            max_exp = max(max_exp, len(entries[(pref, key)]))
            if pref:
                unsafe.add(c)
            unsafe.update(key[1:])
        free = groups[()]
        if (c,) not in free:
            rc = comp.root.map.get((c,))
            free[(c,)] = pools.compact_value(compact_ces(rc)) if rc is not None else special(K_IMPLICIT, 0)
        if c not in suppressed:
            for k in root_starts.get(c, ()):
                if tuple(ucd.nfd(k)) == k and k not in free:
                    free[k] = pools.compact_value(compact_ces(comp.root.map[k]))
        v = block(free[(c,)], {k: x for k, x in free.items() if len(k) > 1})
        prefixed = [pf for pf in groups if pf]
        if prefixed:
            recs = []
            for pf in sorted(prefixed, key=lambda x: -len(x)):
                g = dict((k, x) for k, x in free.items() if len(k) > 1)
                g.update(groups[pf])
                single = g.pop((c,), free[(c,)])
                recs.append((pf, block(single, g)))
            at = len(pools.data)
            pools.data += [v, len(recs)]
            for pf, x in recs:
                pools.data += [len(pf)] + list(reversed(pf)) + [x]
            v = special(K_PREFIX, at)
        values.append(v)
    if max_exp > 60:
        fail(tag + ": an expansion longer than 60")
    ident = "proven_collation_" + tag
    unsafe_r = ranges_of(unsafe)
    with open(out_path, "w", encoding="ascii", newline="\n") as f:
        f.write(SPDX)
        f.write("/* Generated by scripts/generate_collation_data.py from CLDR %s's collation rules for %s. Do not edit. */\n"
                % (CLDR_VERSION, tag))
        f.write("#include \"../proven_internal_collation.h\"\n\n")
        f.write(c_array("keys", "proven_u32", keys, 10))
        f.write(c_array("values", "proven_u32", values, 8))
        f.write(c_array("compact", "proven_u32", pools.compact, 8))
        f.write(c_array("wide", "coll_ce_t", pools.wide, 4, "0x%xull"))
        f.write(c_array("data", "proven_u32", pools.data, 8))
        f.write(c_array("reorder", "proven_u32", [x for r in reorder for x in r], 9))
        f.write(c_array("unsafe", "proven_u32", [x for r in unsafe_r for x in r], 10))
        f.write("\nconst proven_collation_t %s = {\n" % ident)
        f.write("    .tag = \"%s\", .settings = 0x%x, .count = %d, .keys = keys, .values = values,\n" % (tag, settings, len(keys)))
        f.write("    .compact = compact, .wide = wide, .data = data, .primary_base = 0x%xu,\n" % base)
        f.write("    .reorder_count = %d, .reorder = reorder, .unsafe_count = %d, .unsafe = unsafe,\n" % (len(reorder), len(unsafe_r)))
        f.write("    .max_suffix = %d, .max_expansion = %d,\n};\n" % (max_suffix, max_exp))
    size = 8 * len(keys) + 4 * len(pools.compact) + 8 * len(pools.wide) + 4 * len(pools.data) + 12 * len(reorder) + 8 * len(unsafe_r)
    return size, max_suffix, max_exp


def read_parents(common, cldr, tags):
    """Parents that truncation does not give, as the collator's fallback takes them: CLDR's collation
    parents, and the others whose parent has its own collation (nb, nn: no)."""
    out = []
    root = ET.parse(os.path.join(common, "supplemental", "supplementalData.xml")).getroot()
    for pl in root.iter("parentLocales"):
        comp = pl.get("component")
        for e in pl.findall("parentLocale"):
            if e.get("localeRules"):
                continue
            parent = e.get("parent")
            if comp not in (None, "collations"):
                continue
            if comp is None and parent not in tags:
                continue
            for loc in e.get("locales").split():
                out.append((loc, parent))
    return sorted(set(out))


CLDR_VERSION = "49"
UCD_VERSION = "18.0.0"


def conformance_sample(common, path, every=200):
    """Every `every`-th line of CLDR's two conformance files, with the sign of its comparison with the line
    sampled before it by the weights the file states (levels 1 to 3)."""
    def weights(line):
        body = line[line.rindex("[") + 1:line.rindex("]")]
        out = []
        for k, part in enumerate(body.split("|")[:3]):
            out += [int(x, 16) + 1 for x in part.split()] + [0]
        return out
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(SPDX)
        f.write("/* Generated by scripts/generate_collation_data.py: every %dth line of CLDR %s's CollationTest_CLDR_*.txt\n"
                " * (lone surrogates left out), and its order against the line before by the weights there stated. */\n" % (every, CLDR_VERSION))
        f.write("typedef struct { const char *s; unsigned char n; signed char want; } coll_conformance_t;\n")
        for name in ("NON_IGNORABLE", "SHIFTED"):
            rows = []
            with open(os.path.join(common, "uca", "CollationTest_CLDR_%s.txt" % name), encoding="utf-8") as src:
                k = 0
                for line in src:
                    if not line.strip() or line[0] in "#@":
                        continue
                    cps = [int(x, 16) for x in line.split(";")[0].split()]
                    if any(0xD800 <= c <= 0xDFFF for c in cps):
                        continue
                    k += 1
                    if k % every:
                        continue
                    rows.append(("".join(chr(c) for c in cps).encode("utf-8"), weights(line)))
            f.write("static const coll_conformance_t coll_conformance_%s[%d] = {\n" % (name.lower(), len(rows)))
            prev = None
            for b, w in rows:
                want = 0 if prev is None else (prev > w) - (prev < w)
                f.write("    { \"%s\", %d, %d },\n" % ("".join("\\x%02x" % x for x in b), len(b), want))
                prev = w
            f.write("};\n")


def main(argv):
    if len(argv) not in (5, 6):
        fail("usage: generate_collation_data.py UCD_DIR CLDR_COMMON_DIR ALLKEYS OUT_DIR [TESTS_DIR]")
    ucd, root, comp, grp, cldr = load(argv)
    out = argv[4]
    os.makedirs(os.path.join(out, "coll"), exist_ok=True)
    for name in os.listdir(os.path.join(out, "coll")):
        if name.startswith("coll_") and name.endswith(".c"):
            os.remove(os.path.join(out, "coll", name))
    tl = tailorings(cldr)
    tags = [loc for loc, _, _ in tl]
    parents = read_parents(argv[2], cldr, tags)
    sizes = emit_root(comp, root, ucd, grp, tags, parents, os.path.join(out, "collation_tables.h"))
    print("root: %d bytes %r" % (sum(sizes.values()), sizes), file=sys.stderr)
    total = 0
    for loc, typ, text in tl:
        t = comp.compile(text, loc)
        size, ms, me = emit_tailoring(comp, grp, t, loc, os.path.join(out, "coll", "coll_%s.c" % loc))
        total += size
        print("%-12s %-8s %8d bytes  suffix %d expansion %d" % (loc, typ, size, ms, me), file=sys.stderr)
    with open(os.path.join(out, "coll", "coll_all.c"), "w", encoding="ascii", newline="\n") as f:
        f.write(SPDX)
        f.write("/* Generated by scripts/generate_collation_data.py: every tailoring, for a program that names them all. */\n")
        f.write("#include \"../proven_internal_collation.h\"\n#include \"proven/collation_ready.h\"\n\n")
        f.write("const proven_collation_t *const proven_collation_all[] = {\n")
        for t in tags:
            f.write("    &proven_collation_%s,\n" % t)
        f.write("};\nconst proven_size_t proven_collation_all_count = %d;\n" % len(tags))
    ready = os.path.join(out, "..", "include", "proven", "collation_ready.h")
    with open(ready, "w", encoding="ascii", newline="\n") as f:
        f.write("/* SPDX-License-Identifier: MIT */\n#ifndef PROVEN_COLLATION_READY_H\n#define PROVEN_COLLATION_READY_H\n\n")
        f.write("#include \"proven/collation.h\"\n\n")
        f.write("/**\n * @file collation_ready.h\n * @brief Each language's tailoring of the root order, from CLDR %s: name the ones a program\n"
                " *        sorts for in proven_collator_options_t.tailorings. Generated by scripts/generate_collation_data.py.\n"
                " *\n * A constant each, in an object file of its own: a program carries those it names. proven_collation_all\n"
                " * names them all (about 1.5 MB, Chinese's most of it).\n */\n\n" % CLDR_VERSION)
        for t in tags:
            f.write("extern const proven_collation_t proven_collation_%s;\n" % t)
        f.write("\n/** @brief Every tailoring above, for a program that sorts for any language. */\n")
        f.write("extern const proven_collation_t *const proven_collation_all[];\nextern const proven_size_t proven_collation_all_count;\n")
        f.write("\n#endif /* PROVEN_COLLATION_READY_H */\n")
    if len(argv) == 6:
        conformance_sample(argv[2], os.path.join(argv[5], "collation_conformance.h"))
    print("tailorings: %d, %d bytes" % (len(tags), total), file=sys.stderr)
    return tags


if __name__ == "__main__":
    main(sys.argv)
