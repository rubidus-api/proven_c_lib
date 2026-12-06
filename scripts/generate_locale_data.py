#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes locale/src/data/*.c, locale/src/locale_list_ready.h and locale/include/proven/locale_ready.h from CLDR.

    python3 -I scripts/generate_locale_data.py CLDR_DIR ROOT

CLDR_DIR holds the npm packages cldr-core, cldr-dates-full, cldr-numbers-full, cldr-misc-full and cldr-cal-*-full of
one version, unpacked each in a directory of its name. One file is written per language: each of its locales holds what differs from its parent.
"""
import json, os, re, sys
C, OUT = sys.argv[1:3]
load = lambda p: json.load(open(os.path.join(C, p), encoding='utf-8'))
MAIN = os.path.join(C, 'cldr-dates-full/package/main')
VERSION = load('cldr-core/package/package.json')['version']
SUP = lambda n: load('cldr-core/package/supplemental/%s.json' % n)['supplemental']
ALL = sorted(os.listdir(MAIN)); LS = set(ALL)
PAR = SUP('parentLocales')['parentLocales']['parentLocale']
LIKELY = SUP('likelySubtags')['likelySubtags']
CUR = SUP('currencyData')['currencyData']
WEEK = SUP('weekData')['weekData']['firstDay']
PERIODS = SUP('dayPeriods')['dayPeriodRuleSet']
DIGITS = {k: v['_digits'] for k, v in SUP('numberingSystems')['numberingSystems'].items() if v['_type'] == 'numeric'}
AV = ['yMMMM', 'yMMM', 'MMMMd', 'MMMd', 'yMd', 'Md', 'yM', 'Hm', 'hm', 'GyMMMd', 'MMMEd', 'yMMMEd', 'hms', 'Hms']
DAYS = ['sun', 'mon', 'tue', 'wed', 'thu', 'fri', 'sat']; LEN = ['full', 'long', 'medium', 'short']

def parent(t):
    if t == 'und': return None
    if t in PAR: return 'und' if PAR[t] == 'root' else PAR[t]
    while '-' in t:
        t = t.rsplit('-', 1)[0]
        if t in LS: return t
    return 'und'

def region(t):
    p = t.split('-')
    for x in p[1:]:
        if re.fullmatch(r'[A-Z]{2}|\d{3}', x): return x
    for k in (t, '-'.join(p[:2]), p[0]):
        if k in LIKELY: return LIKELY[k].split('-')[-1]
    return '001'

def currency(r):
    best = None
    for c in CUR['region'].get(r, []):
        for code, v in c.items():
            if '_to' not in v and v.get('_tender') != 'false' and '_from' in v and (best is None or v['_from'] > best[0]): best = (v['_from'], code)
    return best[1] if best else 'XXX'

def periods(l, g):
    rules = PERIODS[l] if l in PERIODS else PERIODS[l.split('-')[0]]
    names = g['dayPeriods']['format']['abbreviated']; out = []
    span = [(k, int(v['_from'][:2]), int(v['_before'][:2])) for k, v in rules.items() if '_from' in v]
    for h in range(24):
        hit = [k for k, a, b in span if a <= h < b or (a > b and (h >= a or h < b))]
        assert len(hit) == 1, (l, h, hit)
        out.append(names[hit[0]] + '\x01')
    return ''.join(out)

def fields(l):
    g = load('cldr-dates-full/package/main/%s/ca-gregorian.json' % l)['main'][l]['dates']['calendars']['gregorian']
    f = []
    for kind, keys in (('months', [str(i) for i in range(1, 13)]), ('days', DAYS)):
        for ctx in ('format', 'stand-alone'):
            for w in ('wide', 'abbreviated', 'narrow'): f += [g[kind][ctx][w][k] for k in keys]
    for w in ('wide', 'abbreviated', 'narrow'): f += [g['dayPeriods']['format'][w][k] for k in ('am', 'pm')]
    for e in ('eraNames', 'eraAbbr'): f += [g['eras'][e][k] for k in ('0', '1')]
    def val(v):
        if isinstance(v, str): return v
        assert v['_numbers'] == 'M=romanlow', v            # Hawaiian: the month in Roman numerals, R here
        return v['_value'].replace('M', 'R')
    for k in ('dateFormats', 'timeFormats'): f += [val(g[k][x]) for x in LEN]
    f += [g['dateTimeFormats-atTime']['standard'][x] for x in LEN]
    av = g['dateTimeFormats']['availableFormats']
    # gd writes Y, the week's year, where it means y.
    f += [av[k].replace('Y', 'y') if isinstance(av.get(k), str) else '' for k in AV]
    assert len(f) == 150, len(f)
    n = load('cldr-numbers-full/package/main/%s/numbers.json' % l)['main'][l]['numbers']
    sysn = n['defaultNumberingSystem']; sysn = sysn if sysn in DIGITS else 'latn'
    def syms(s, ks): y = n.get('symbols-numberSystem-' + s, n['symbols-numberSystem-latn']); return [y[k] for k in ks]
    f += ['' if sysn == 'latn' else DIGITS[sysn]] + syms(sysn, ('decimal', 'group', 'minusSign', 'plusSign', 'percentSign', 'perMille', 'infinity', 'nan'))
    pat = lambda k, s: n.get(k + '-numberSystem-' + s, n[k + '-numberSystem-latn'])
    f += [pat('decimalFormats', sysn)['standard'], pat('percentFormats', sysn)['standard'], pat('currencyFormats', sysn)['standard'], pat('currencyFormats', sysn)['accounting'], str(n['minimumGroupingDigits'])]
    f += syms('latn', ('decimal', 'group', 'minusSign', 'percentSign'))
    y = n.get('symbols-numberSystem-' + sysn, n['symbols-numberSystem-latn'])
    f += [y.get('currencyDecimal', ''), y.get('currencyGroup', '')]
    # what B is at each hour, where a time is written with it (Traditional Chinese)
    f += [periods(l, g) if any('B' in re.sub("'[^']*'", '', val(x)) for x in g['timeFormats'].values()) else '']
    r = region(l)
    f += [currency(r), str(DAYS.index(WEEK.get(r, WEEK['001']))), 'h' if re.search('[hK]', re.sub("'[^']*'", '', val(g['timeFormats']['short']))) else 'H', region(l), next((x for x in l.split('-')[1:] if re.fullmatch('[A-Z][a-z]{3}', x)), (LIKELY.get(l) or LIKELY.get(l.split('-')[0]) or 'und-Zyyy').split('-')[1])]
    assert len(f) == 176, len(f)
    c = load('cldr-numbers-full/package/main/%s/currencies.json' % l)['main'][l]['numbers']['currencies']
    sym = {k: (v.get('symbol', k), v.get('symbol-alt-narrow', '')) for k, v in c.items()}
    return f, {k: v[0] for k, v in sym.items() if v[0] != k}

# Plural rules (RFC-0066), as a program read by locale_plural.c: for each form but other, its letter, its condition
# and ';'. A condition is relations joined by '&' (and) and '|' (or, lower); a relation is an operand letter, '%' and a
# modulus if any, '=' or '!', and values and ranges (a~b) joined by ','. e is CLDR's e and c.
FORMS = 'zotfmx'                      # zero one two few many other
FORM = {k: FORMS[i] for i, k in enumerate(('zero', 'one', 'two', 'few', 'many', 'other'))}

def rule(text):
    out = []
    for alt in text.split(' or '):
        rel = []
        for r in alt.split(' and '):
            m = re.fullmatch(r'\s*([nivwftce])\s*(?:%\s*(\d+))?\s*(!=|=)\s*([\d., ]+)\s*', r)
            assert m, (text, r)
            vals = ','.join(x.strip().replace('..', '~') for x in m[4].split(','))
            rel.append(m[1].replace('c', 'e') + ('%' + m[2] if m[2] else '') + ('!' if m[3] == '!=' else '=') + vals)
        out.append('&'.join(rel))
    return '|'.join(out)

def rules(d):
    return ''.join(FORM[k.rsplit('-', 1)[1]] + rule(v.split('@')[0]) + ';' for k, v in sorted(d.items(), key=lambda kv: FORMS.index(FORM[kv[0].rsplit('-', 1)[1]]))
                   if not k.endswith('-other'))

CARD = SUP('plurals')['plurals-type-cardinal']; ORD = SUP('ordinals')['plurals-type-ordinal']; RANGE = SUP('pluralRanges')['plurals']

def by_truncation(t, table):
    """As ICU looks plural data up: the tag, then cut from its end; the root is und."""
    while True:
        if t in table: return table[t]
        if '-' not in t: return table.get('und', {})
        t = t.rsplit('-', 1)[0]

def ranges(d):
    return ''.join(FORM[m[1]] + FORM[m[2]] + FORM[v] for k, v in sorted(d.items()) for m in [re.fullmatch(r'pluralRange-start-(\w+)-end-(\w+)', k)])

LISTS = ['standard', 'standard-short', 'standard-narrow', 'or', 'or-short', 'or-narrow', 'unit', 'unit-short', 'unit-narrow']
UNITS = ['year', 'quarter', 'month', 'week', 'day', 'hour', 'minute', 'second']

def p2(l):
    """Strings 177 to 179: plurals (cardinal, ordinal, ranges), lists (9 kinds x start, middle, end, two),
    relative times (8 units x the words for -2..2, the future by form, the past by form); fields ended by 1."""
    pl = rules(by_truncation(l, CARD)) + '\x01' + rules(by_truncation(l, ORD)) + '\x01' + ranges(by_truncation(l, RANGE)) + '\x01'
    lp = load('cldr-misc-full/package/main/%s/listPatterns.json' % l)['main'][l]['listPatterns']
    li = ''.join(lp['listPattern-type-' + k][x] + '\x01' for k in LISTS for x in ('start', 'middle', 'end', '2'))
    df = load('cldr-dates-full/package/main/%s/dateFields.json' % l)['main'][l]['dates']['fields']
    rt = ''
    for u in UNITS:
        f = df[u]
        rt += ''.join(f.get('relative-type-%d' % k, '') + '\x01' for k in (-2, -1, 0, 1, 2))
        for side in ('future', 'past'):
            ps = f.get('relativeTime-type-' + side, {})
            rt += ''.join(ps.get('relativeTimePattern-count-' + k, '') + '\x01' for k in ('zero', 'one', 'two', 'few', 'many', 'other'))
    return [pl, li, rt]

P2 = {l: p2(l) for l in ALL}

DEF = load('cldr-core/package/defaultContent.json')['defaultContent']
DATA = {l: fields(l) for l in ALL}

def lit(b):
    """A UTF-8 C literal, in ASCII."""
    out = []; line = ''
    for ch in b:
        o = ord(ch)
        if ch == '\0': s = '\\000'
        elif ch in '"\\': s = '\\' + ch
        elif ch == '?': s = '\\?'
        elif 32 <= o < 127: s = ch
        elif o < 160: s = ''.join('\\%03o' % x for x in ch.encode())
        elif o < 0x10000: s = '\\u%04x' % o
        else: s = '\\U%08x' % o
        if len(line) + len(s) > 118: out.append(line); line = ''
        line += s
    out.append(line)
    return '\n'.join('    u8"%s"' % x for x in out)

OWN = {}

def pack(own):
    text = ''; at = {}; ids = sorted(own); offs = []; n = 0
    for i in ids:
        v = own[i]
        if v not in at: at[v] = n; text += v + '\0'; n += len(v.encode()) + 1
        offs.append(at[v])
    assert n < 65536
    return ids, offs, text, n

def folded(t):
    txt = '\n'.join(t)
    txt = re.sub(r'(static const proven_u\d+ \w+\[\d+\] = \{ )(.*?)( \};)', lambda m: m[1].rstrip() + '\n' + '\n'.join('    ' + x for x in (lambda a: [', '.join(a[i:i + 28]) + (',' if i + 28 < len(a) else '') for i in range(0, len(a), 28)])(m[2].split(', '))) + '\n};', txt)
    return txt

def depth(l): return 0 if l == 'und' else 1 + depth(parent(l))
cname = lambda l: 'proven_locale_' + ('root' if l == 'und' else l.replace('-', '_'))
by = {}
for l in ALL: by.setdefault(l.split('-')[0], []).append(l)
size = 0
os.makedirs(os.path.join(OUT, 'locale/src/data'), exist_ok=True)
for lang, ls in sorted(by.items()):
    t = ['/* SPDX-License-Identifier: MIT AND Unicode-3.0 */', '/* Generated by scripts/generate_locale_data.py from CLDR %s (THIRD_PARTY_NOTICES.md). */' % VERSION, '#include "../proven_internal_locale.h"', '']
    for l in sorted(ls, key=lambda x: (x.count('-'), x)):
        p = parent(l); f, cur = DATA[l]; pf, pc = DATA[p] if p else ([None] * 176, {})
        own = {i: v for i, v in enumerate(f) if v != pf[i]}
        dc = {k: v for k, v in cur.items() if pc.get(k) != v}
        dc.update({k: k for k in pc if k not in cur})
        if dc: own[176] = ''.join(k + v + '\x01' for k, v in sorted(dc.items()))
        for k, v in enumerate(P2[l]):
            if v != (P2[p][k] if p else ''): own[177 + k] = v
        ids, offs, text, n = pack(own)
        OWN[l] = (ids, offs, text.encode())
        size += n + 3 * len(ids) + 48
        c = cname(l); s = c[7:]
        if ids:
            t += ['static const proven_u8 %s_ids[%d] = { %s };' % (s, len(ids), ', '.join(map(str, ids))),
                  'static const proven_u16 %s_at[%d] = { %s };' % (s, len(ids), ', '.join(map(str, offs))),
                  'static const unsigned char %s_text[] =' % s, lit(text[:-1]) + ';']
        t += ['const proven_locale_t %s = { .tag = LOC_TAG("%s"), .parent = %s, .calendar = &proven_calendar_gregorian' % (c, l, '&' + cname(p) if p else '0')
              + (', .ids = %s_ids, .at = %s_at, .text = %s_text, .count = %d, .size = sizeof %s_text };' % (s, s, s, len(ids), s) if ids else ' };'), '']
    txt = folded(t)
    open(os.path.join(OUT, 'locale/src/data/locale_%s.c' % ('root' if lang == 'und' else lang)), 'w').write(txt)
open(os.path.join(OUT, 'locale/src/locale_list_ready.h'), 'w').write('/* SPDX-License-Identifier: MIT AND Unicode-3.0 */\n/* Generated by scripts/generate_locale_data.py: by tag, as bytes compare. */\n' + ''.join('&%s,\n' % cname(l) for l in sorted(ALL)))
open(os.path.join(OUT, 'locale/include/proven/locale_ready.h'), 'w').write('''/* SPDX-License-Identifier: MIT AND Unicode-3.0 */
#ifndef PROVEN_LOCALE_READY_H
#define PROVEN_LOCALE_READY_H

#include "proven/locale.h"

/**
 * @file locale_ready.h
 * @brief The ready locales of CLDR %s, one object each: a program links those it names.
 *
 * Generated by scripts/generate_locale_data.py.
 */

#define PROVEN_LOCALE_CLDR_VERSION "%s"

''' % (VERSION, VERSION) + ''.join('extern const proven_locale_t %s;\n' % cname(l) for l in ALL) + '\n/* A language with the region it is taken to be of. */\n' + ''.join('#define %s %s\n' % (cname(d), cname(parent(d))) for d in sorted(DEF) if d not in LS and parent(d) != 'und') + '\n#endif /* PROVEN_LOCALE_READY_H */\n')
# what a tag without its script means: zh-TW is zh-Hant-TW
def script(lang, r):
    for k in ('%s-%s' % (lang, r), 'und-' + r, lang):
        v = LIKELY.get(k, '').split('-')
        if v[0] == lang and len(v) > 1: return v[1]
al = []
for l in sorted(set(ALL) | set(DEF)):
    m = re.fullmatch(r'([a-z]+)-([A-Z][a-z]{3})-([A-Z]{2}|\d{3})', l)
    if not m: continue
    t = m[1] + '-' + m[3]
    if t in LS or script(m[1], m[3]) != m[2]: continue
    to = l if l in LS else m[1] + '-' + m[2] if m[1] + '-' + m[2] in LS else None
    if to and not (to.count('-') == 1 and LIKELY[m[1]].split('-')[1] == m[2]): al.append((t, to))
frac = sorted((k, int(v['_digits'])) for k, v in CUR['fractions'].items() if k != 'DEFAULT' and v['_digits'] != '2')
open(os.path.join(OUT, 'locale/src/locale_tables.h'), 'w').write('/* SPDX-License-Identifier: MIT AND Unicode-3.0 */\n/* Generated by scripts/generate_locale_data.py. */\n\n/* A tag without its script, and whose it is. */\nstatic const char *const loc_aliases[][2] = {\n'
    + ''.join('    { "%s", "%s" },\n' % x for x in al) + '};\n\n/* Currencies whose smallest unit is not a hundredth: the digits of one. */\nstatic const struct { char code[4]; proven_u8 digits; } loc_fractions[] = {\n'
    + ''.join('    { "%s", %d },\n' % x for x in frac) + '};\n')
# The months, eras and patterns of other calendars: one file a calendar, which a program that shows it names.
X = {'months': 180, 'eras': 236, 'dates': 246, 'leap': 250, 'years': 252, 'narrow': 253, 'numeric': 254}
CALS = {'buddhist': ['0'], 'chinese': [], 'coptic': ['1'], 'dangi': [], 'ethiopic': ['1'], 'hebrew': ['0'], 'indian': ['0'], 'islamic': ['0'],
        'japanese': ['232', '233', '234', '235', '236'], 'persian': ['0'], 'roc': ['1']}

def xfields(c, eras, l):
    g = load('cldr-cal-%s-full/package/main/%s/ca-%s.json' % (c, l, c))['main'][l]['dates']['calendars'][c]
    f = {}
    if c not in ('buddhist', 'japanese', 'roc'):
        keys = [str(i) for i in range(1, 14)] + ['7-yeartype-leap']
        for a, ctx in enumerate(('format', 'stand-alone')):
            for b, w in enumerate(('wide', 'abbreviated')):
                for k, key in enumerate(keys):
                    if key in g['months'][ctx][w]: f[X['months'] + 28 * a + 14 * b + k] = g['months'][ctx][w][key]
        mp = g.get('monthPatterns')
        if mp:
            f[X['leap']] = mp['format']['wide']['leap']; f[X['leap'] + 1] = mp['format']['abbreviated']['leap']; f[X['numeric']] = mp['numeric']['all']['leap']
            y = g['cyclicNameSets']['years']['format']['abbreviated']
            f[X['years']] = ''.join(y[str(i)] + '\x01' for i in range(1, 61))
    E = g.get('eras', {})
    for a, w in enumerate(('eraNames', 'eraAbbr')):
        for k, key in enumerate(eras): f[X['eras'] + 5 * a + k] = E[w][key]
    if eras: f[X['narrow']] = ''.join(E['eraNarrow'][k] + '\x01' for k in eras)
    for k, x in enumerate(LEN):
        v = g['dateFormats'][x]
        if not isinstance(v, str):
            n, v = v['_numbers'], v['_value']
            # Numbers not in digits have letters of their own: R a month in Roman numerals, J a Japanese year, D a Chinese
            # day, A and I a Hebrew year and day; a pattern in Chinese digits begins with 2.
            v = {'M=romanlow': lambda: v.replace('M', 'R'), 'y=jpanyear': lambda: re.sub('y+', 'J', v), 'd=hanidays': lambda: re.sub('d+', 'D', v),
                 'hebr': lambda: re.sub('d+', 'I', re.sub('y+', 'A', v)), 'hanidec': lambda: '\x02' + v}[n]()
        # A few write Y, the week's year, where they mean y.
        f[X['dates'] + k] = v.replace('Y', 'y')
    return f

xsize = 0
os.makedirs(os.path.join(OUT, 'locale/src/names'), exist_ok=True)
for c, eras in CALS.items():
    if not os.path.isdir(os.path.join(C, 'cldr-cal-%s-full' % c)): sys.exit('cldr-cal-%s-full is not there' % c)
    XD = {l: xfields(c, eras, l) for l in ALL}
    t = ['/* SPDX-License-Identifier: MIT AND Unicode-3.0 */', '/* Generated by scripts/generate_locale_data.py from CLDR %s (THIRD_PARTY_NOTICES.md). */' % VERSION, '#include "../proven_internal_locale.h"', '']
    kept = []
    for l in sorted(ALL, key=lambda l: (depth(l), l)):
        p = parent(l); own = {k: v for k, v in XD[l].items() if not p or XD[p].get(k) != v}
        if p: assert set(XD[p]) <= set(XD[l]), (c, l)
        if not own: continue
        while p and p not in kept: p = parent(p)
        kept.append(l)
        ids, offs, text, n = pack(own); xsize += n + 3 * len(ids) + 48
        s = 'n_' + l.replace('-', '_')
        t += ['static const proven_u8 %s_ids[%d] = { %s };' % (s, len(ids), ', '.join(map(str, ids))), 'static const proven_u16 %s_at[%d] = { %s };' % (s, len(ids), ', '.join(map(str, offs))),
              'static const unsigned char %s_text[] =' % s, lit(text[:-1]) + ';',
              'static const proven_locale_t %s = { .tag = LOC_TAG("%s"), .parent = %s, .ids = %s_ids, .at = %s_at, .text = %s_text, .count = %d, .size = sizeof %s_text };' % (s, l, '&n_' + p.replace('-', '_') if p else '0', s, s, s, len(ids), s), '']
    t += ['static const proven_locale_t *const n_all[] = {'] + ['    &n_%s,' % l.replace('-', '_') for l in kept] + ['};',
          'const proven_locale_names_t proven_locale_names_%s = { .calendar = LOC_TAG("%s"), .names = n_all, .count = sizeof n_all / sizeof n_all[0] };' % (c, c), '']
    open(os.path.join(OUT, 'locale/src/names/names_%s.c' % c), 'w').write(folded(t))
print('names', xsize, 'bytes')

# and the same as a file, in an order in which a parent comes before its children: proven_locale_file_open reads it
if len(sys.argv) > 3:
    import struct
    order = sorted(ALL, key=lambda l: (depth(l), l)); index = {l: i for i, l in enumerate(order)}
    blob = b''
    for l in order:
        ids, offs, text = OWN[l]; t = l.encode(); p = parent(l)
        blob += struct.pack('<BHHI', len(t), index[p] if p else 0xffff, len(ids), len(text)) + t + bytes(ids) + struct.pack('<%dH' % len(offs), *offs) + text
    open(sys.argv[3], 'wb').write(b'PVLOCALE' + struct.pack('<III', 2, len(order), len(blob)) + blob)
print(VERSION, len(ALL), 'locales', len(by), 'files', size, 'bytes of data')
