#!/usr/bin/env python3
"""objc-surface.py: no Objective-C outside the three Apple walls (G.3; narrowed to this one job by DOC.3).

Fails when
  1. a .mm or .m file exists under Classes/, port/src/ or the repo root that is not one of WALLS;
  2. a .cpp/.c/.h file under Classes/ or port/src/ has an ObjC message send `[obj sel:]`, an `@interface`,
     `@implementation`, `@protocol`, `@selector` or an `@"..."` literal (comments and strings stripped).
`CG*`/`UI*`/`NS*` identifiers are the engine's own eden_base.h types and are not counted.

  python3 -I port/tools/objc-surface.py --check        # CI (gates.sh, linux)"""
import os, re, sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WALLS = {'port/src/seam/AppleNet_native.mm', 'port/src/seam/AppleSession_native.mm', 'port/src/seam/IOSKeyboard_native.mm'}
ROOTS = ['Classes', 'port/src']
SKIP_DIRS = {'zstd', 'vendor'}          # third-party code

SEND = re.compile(r'\[\s*([A-Za-z_]\w*(?:\[[^\[\]]*\])?(?:\s*(?:->|\.)\s*\w+(?:\[[^\[\]]*\])?)*|\[[^\[\]]*\]|self|super)\s+([a-zA-Z_]\w*)\s*([:\]])')
DIRECTIVE = re.compile(r'@(?:interface|implementation|protocol|selector)\b')
NOTOBJC = set('if for while return sizeof case switch else delete new'.split())

def strip(src):
    src = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), src, flags=re.S)
    src = re.sub(r'//[^\n]*', '', src)
    src = re.sub(r'(?<!@)"(?:\\.|[^"\\\n])*"', 'S', src)
    return re.sub(r"'(?:\\.|[^'\\\n])'", 'C', src)

def walk():
    for r in ROOTS:
        for d, dirs, fs in os.walk(os.path.join(REPO, r)):
            dirs[:] = [x for x in dirs if x not in SKIP_DIRS]
            for f in fs:
                p = os.path.join(d, f)
                if not os.path.islink(p):   # native/CMakeLists.txt links wrong-case names into Classes/ on Linux
                    yield p, os.path.relpath(p, REPO)
    for f in os.listdir(REPO):
        if f.endswith(('.mm', '.m', '.cpp', '.h')):
            yield os.path.join(REPO, f), f

def main():
    bad = []
    for p, rel in walk():
        if rel.endswith(('.mm', '.m')):
            if rel not in WALLS:
                bad.append('%s: Objective-C outside the Apple walls' % rel)
        elif rel.endswith(('.cpp', '.c', '.h')):
            s = strip(open(p, encoding='utf-8', errors='replace').read())
            n = sum(1 for m in SEND.finditer(s) if m.group(1).split()[0] not in NOTOBJC) + len(DIRECTIVE.findall(s))
            if n:
                bad.append('%s: %d Objective-C construct(s) in a C++ file' % (rel, n))
    if bad:
        print('objc-surface: FAIL')
        for b in bad:
            print('  ' + b)
        return 1
    print('objc-surface: ok (%d walls)' % len(WALLS))
    return 0

if __name__ == '__main__':
    if '--check' not in sys.argv[1:]:
        sys.exit(__doc__)
    sys.exit(main())
