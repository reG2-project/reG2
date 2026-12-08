#!/usr/bin/env python3
"""reG2's own menu texts in the port's languages: port/resources/translations/<code>_ui.txt.

build: from the translators' r2_<code>.txt ([r2_NNN] keys, kTranslations' mPortKey in port/src/settings.cpp and
       touch_controls.cpp's kLabelKeys) and GTA2 Manager's key names <code>_bob.txt (k* keys, as [kn_<DIK hex>] where
       they differ from English).
check: every <code>_ui.txt formats the English text's arguments and fits the buffers it goes through; exit 1 if not.

  ui_translations.py build --r2 DIR --bob DIR [code ...]
  ui_translations.py check [--report]
"""
import argparse
import os
import re
import struct
import sys

PORT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
OUT = os.path.join(PORT, 'resources', 'translations')
CODES = ['pl', 'pt_BR', 'pt_PT', 'nl', 'ru', 'uk', 'tr', 'zh_CN']

# GTA2 Manager's key names (bob_?.gxt) by DirectInput code.
BOB_DIK = {
    'kesc': 0x01, 'k1': 0x02, 'k2': 0x03, 'k3': 0x04, 'k4': 0x05, 'k5': 0x06, 'k6': 0x07, 'k7': 0x08, 'k8': 0x09, 'k9': 0x0A,
    'k0': 0x0B, 'kminus': 0x0C, 'kequals': 0x0D, 'kback': 0x0E, 'ktab': 0x0F, 'klbrack': 0x1A, 'krbrack': 0x1B,
    'kreturn': 0x1C, 'klctrl': 0x1D, 'ksemico': 0x27, 'kapostr': 0x28, 'kgrave': 0x29, 'klshift': 0x2A, 'kbacksl': 0x2B,
    'kcomma': 0x33, 'kperiod': 0x34, 'kslash': 0x35, 'krshift': 0x36, 'knp*': 0x37, 'klalt': 0x38, 'kspace': 0x39,
    'kcapita': 0x3A, 'kf2': 0x3C, 'kf3': 0x3D, 'kf4': 0x3E, 'kf5': 0x3F, 'kf6': 0x40, 'kf7': 0x41, 'kf8': 0x42,
    'kf9': 0x43, 'kf10': 0x44, 'knumlck': 0x45, 'kscroll': 0x46, 'knp7': 0x47, 'knp8': 0x48, 'knp9': 0x49, 'knp-': 0x4A,
    'knp4': 0x4B, 'knp5': 0x4C, 'knp6': 0x4D, 'knp+': 0x4E, 'knp1': 0x4F, 'knp2': 0x50, 'knp3': 0x51, 'knp0': 0x52,
    'knp.': 0x53, 'kf11': 0x57, 'kf12': 0x58, 'kf13': 0x64, 'kf14': 0x65, 'kf15': 0x66, 'kkana': 0x70, 'kconv': 0x79,
    'knoconv': 0x7B, 'kyen': 0x7D, 'knp=': 0x8D, 'kcircum': 0x90, 'kat': 0x91, 'k:': 0x92, 'k_': 0x93, 'kkanji': 0x94,
    'kstop': 0x95, 'kax': 0x96, 'kunlab': 0x97, 'knpent': 0x9C, 'krctrl': 0x9D, 'knp,': 0xB3, 'knp/': 0xB5,
    'ksysrq': 0xB7, 'kralt': 0xB8, 'khome': 0xC7, 'kup': 0xC8, 'kprior': 0xC9, 'kleft': 0xCB, 'kright': 0xCD,
    'kend': 0xCF, 'kdown': 0xD0, 'knext': 0xD1, 'kinsert': 0xD2, 'kdelete': 0xD3, 'klwin': 0xDB, 'krwin': 0xDC,
    'kapps': 0xDD,
}

HEADER = """reG2's own menu texts and key names ({code}), next to {code}.txt; built by port/tools/ui_translations.py.
Format: a line [KEY], then the text on the next lines. [r2_NNN]: a text of settings.cpp's kTranslations (mPortKey) or
touch_controls.cpp's kLabelKeys; [kn_XX]: the key with DirectInput code XX in the controls page.
A text with a number (%d) may give its plural forms separated by |: one|few|many in Polish, Russian and Ukrainian,
one|other in the others (CLDR rules, PortSettings::TranslatePlural); a missing form takes the last one given.
Keep the English text's % conversions in their order. ui_translations.py check tests both and the buffers' sizes.
"""


def read_keyed(path):
    """[key] / text files: {key: text}, in order."""
    out, key = {}, None
    with open(path, encoding='utf-8-sig') as f:
        for line in f.read().split('\n'):
            line = line.rstrip('\r')
            m = re.fullmatch(r'\[([^\]]{1,16})\]', line)
            if m:
                key = m.group(1)
                out[key] = ''
            elif key is not None:
                out[key] = out[key] + '\n' + line if out[key] else line
    return {k: v.rstrip('\n') for k, v in out.items()}


def c_strings(src, start):
    """The top-level brace entries of the C array starting after src[start]."""
    depth, i, instr, begin, ents = 0, start, False, 0, []
    while True:
        c = src[i]
        if instr:
            if c == '\\':
                i += 2
                continue
            if c == '"':
                instr = False
        elif c == '"':
            instr = True
        elif c == '{':
            if depth == 0:
                begin = i
            depth += 1
        elif c == '}':
            if depth == 0:
                return ents
            depth -= 1
            if depth == 0:
                ents.append(src[begin:i + 1])
        i += 1


def port_keys():
    """{r2 key: English} from settings.cpp's kTranslations and touch_controls.cpp's kLabelKeys."""
    src = open(os.path.join(PORT, 'src', 'settings.cpp'), encoding='utf-8').read()
    head = 'const Translation kTranslations[] = {'
    keys = {}
    for e in c_strings(src, src.index(head) + len(head)):
        m = re.match(r'\{L"((?:[^"\\]|\\.)*)",\s*(?:NULL|"[^"]*"),\s*"(r2_\d+)"', e)
        if m:
            keys[m.group(2)] = m.group(1).replace('\\"', '"')
    touch = open(os.path.join(PORT, 'src', 'touch_controls.cpp'), encoding='utf-8').read()
    labels = re.search(r'kLabels\[5\]\[kNumLabels\] = \{\s*\{([^}]*)\}', touch).group(1)
    english = re.findall(r'"((?:[^"\\]|\\.)*)"', labels)
    tkeys = re.search(r'kLabelKeys\[kNumLabels\] = \{([^}]*)\}', touch).group(1)
    for k, e in zip(re.findall(r'"(r2_\d+)"|NULL', tkeys), english):
        if k:
            keys[k] = e.replace('\\n', ' ')
    return keys


def build(args):
    keys = port_keys()
    en_bob = read_keyed(os.path.join(args.bob, 'en_bob.txt'))
    for code in args.codes or CODES:
        r2_path = os.path.join(args.r2, 'r2_%s.txt' % code)
        if not os.path.exists(r2_path):
            print('%s: no %s' % (code, r2_path))
            continue
        r2 = read_keyed(r2_path)
        lines = [HEADER.format(code=code)]
        missing = [k for k in keys if not r2.get(k)]
        for k in sorted(keys):
            if r2.get(k):
                lines.append('[%s]\n%s\n' % (k, r2[k]))
        bob_path = os.path.join(args.bob, '%s_bob.txt' % code)
        if os.path.exists(bob_path):
            bob = read_keyed(bob_path)
            for name, dik in sorted(BOB_DIK.items(), key=lambda kv: kv[1]):
                if bob.get(name) and bob[name] != en_bob.get(name):
                    lines.append('[kn_%02X]\n%s\n' % (dik, bob[name]))
        with open(os.path.join(OUT, '%s_ui.txt' % code), 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines))
        print('%s: %d texts, %d missing %s' % (code, len(keys) - len(missing), len(missing), ' '.join(missing)))


CONV = re.compile(r'%(?:%|[-+ #0-9.]*((?:[lh]{0,2})[a-zA-Z]))')


def conversions(text):
    return [m.group(1) for m in CONV.finditer(text) if m.group(1)]


# Buffers a text goes through, in characters without the terminating 0 (see the call sites), and its arguments' longest
# lengths in the formatted text: a number by its conversion, a string by the texts it is formatted with.
DEFAULT_LIMIT = 200  # PortSettings::kMaxText, the translation cache, help lines (DrawHelp), welcome's Width
VALUE_LIMIT = 95  # PortSettings::kValueLength, menu.cpp kTextLength: values, key names, item texts
LIMITS = {
    'MULTIPLAYER': 49, 'SOON': 49, 'LOAD GAME': 49,  # the frontend's MenuItem/MenuElement texts (50)
    'NEEDS %ls': 63,  # menu.cpp DrawRequirement text[64]
    '%u FPS': 31,  # frame_loop.cpp text[32]
    'YOUR %ls AUTOSAVE WILL BE REPLACED': 159,  # options_menu.cpp DialogQuestion text[160]
}
SHORT = 40  # shorter English texts are names, values and titles: VALUE_LIMIT (DrawTitle, Value, ItemValues)
NUMBER = {'d': 11, 'u': 10, 'lc': 1, 'c': 1}
STRING_ARGS = {
    'NEEDS %ls': ['DAY-NIGHT CYCLE', 'TWIN STICK', '*names'],
    '%ls (%ls)': ['BILINEAR', 'ORIGINAL'],
    '30 (%ls)': ['ORIGINAL'],
    'YOUR %ls AUTOSAVE WILL BE REPLACED': ['DOWNTOWN', 'RESIDENTIAL', 'INDUSTRIAL'],
    'WHEEL %ls': [1],
    '%ls: RETRY': [10],
    'BEFORE: %ls': [79], 'RETRY: %ls': [79], 'RESTART: %ls': [79],  # job titles, cut to fit (FitText, Format)
}
KEY_NAME_LIMIT = 23  # menu.cpp KeyName mName[24]
TOUCH_LIMIT = 31  # touch_controls.cpp MakeLabels texts[32]


def kanji_chars(path):
    """The characters zh_CN.kanji has (KIDX), None without it."""
    if not os.path.exists(path):
        return None
    data = open(path, 'rb').read()
    pos = 6
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack('<I', data[pos + 4:pos + 8])[0]
        if cid == b'KIDX':
            idx = struct.unpack('<%dH' % (size // 2), data[pos + 8:pos + 8 + size])
            # The text codes of port/src/kanji.cpp: a code point ending in 00 is 0xF000 | its high byte.
            code = lambda cp: cp << 8 if cp < 0x100 else (0xF000 | cp >> 8 if cp & 0xFF == 0 else cp)
            return {cp for cp in range(0x10000) if idx[code(cp)] != 0xFFFF}
        pos += 8 + size
    return None


def check(args):
    keys = port_keys()
    touch = open(os.path.join(PORT, 'src', 'touch_controls.cpp'), encoding='utf-8').read()
    touch_keys = set(re.findall(r'"(r2_\d+)"', re.search(r'kLabelKeys\[kNumLabels\] = \{([^}]*)\}', touch).group(1)))
    by_english = {v: k for k, v in keys.items()}
    names = [v for v in keys.values() if len(v) <= 20 and '%' not in v]
    errors, report = [], []
    for code in CODES:
        path = os.path.join(OUT, '%s_ui.txt' % code)
        if not os.path.exists(path):
            continue
        texts = read_keyed(path)
        glyphs = kanji_chars(os.path.join(PORT, 'resources', 'fonts', 'zh_CN.kanji')) if code.startswith('zh') else None

        def translated(english):
            return texts.get(by_english.get(english, ''), english)

        for key, text in texts.items():
            where = '%s %s' % (code, key)
            if glyphs is not None:
                lacking = sorted({c for c in text if ord(c) > 0x20 and c != '|' and ord(c) not in glyphs})
                if lacking:
                    errors.append('%s: not in zh_CN.kanji: %s' % (where, ''.join(lacking)))
            if key.startswith('kn_'):
                if len(text) > KEY_NAME_LIMIT:
                    errors.append('%s: key name %d > %d characters' % (where, len(text), KEY_NAME_LIMIT))
                continue
            if key not in keys:
                errors.append('%s: no such key' % where)
                continue
            english = keys[key]
            if len(text) > DEFAULT_LIMIT:
                errors.append('%s: %d > %d characters' % (where, len(text), DEFAULT_LIMIT))
            limit = TOUCH_LIMIT if key in touch_keys else LIMITS.get(english, VALUE_LIMIT if len(english) < SHORT else DEFAULT_LIMIT)
            want = conversions(english)
            longest = 0
            for form in text.split('|'):
                got = conversions(form)
                if got != want[:len(got)]:
                    errors.append('%s: conversions %s, English %s' % (where, got, want))
                length = len(CONV.sub('', form))
                strings = list(STRING_ARGS.get(english, []))
                for conv in got:
                    if conv == 'ls':
                        arg = strings.pop(0) if strings else 30
                        if arg == '*names':
                            arg = max(len(translated(n)) for n in names)
                        elif isinstance(arg, str):
                            alts = [arg] + [a for a in strings if isinstance(a, str) and a != '*names']
                            arg = max(len(translated(a)) for a in alts)
                            strings = []
                        length += arg
                    else:
                        length += NUMBER.get(conv, 11)
                longest = max(longest, length)
                if length > limit:
                    errors.append('%s: "%s" up to %d characters formatted > %d' % (where, form, length, limit))
            report.append((limit - longest, code, key, longest, limit, english))
    if args.report:
        for room, code, key, longest, limit, english in sorted(report)[:40]:
            print('%-6s %-7s %3d/%3d  %s' % (code, key, longest, limit, english))
    for e in errors:
        print(e)
    print('%d problems' % len(errors))
    return 1 if errors else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('--r2', required=True)
    b.add_argument('--bob', required=True)
    b.add_argument('codes', nargs='*')
    c = sub.add_parser('check')
    c.add_argument('--report', action='store_true', help='the texts nearest their buffer\'s size')
    args = parser.parse_args()
    return build(args) or 0 if args.cmd == 'build' else check(args)


if __name__ == '__main__':
    sys.exit(main())
