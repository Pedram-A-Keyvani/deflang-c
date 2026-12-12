#!/usr/bin/env python3
"""examples.py [DIR]: run the examples written above the words of a package.

An example is a comment over a word:

    // Example: sum of [1, 2, 3]
    //          → 6

The result after → is checked when it is one value: a number, True or False, nothing, a text in
"double quotes" (as JSON writes it), a text in 'single quotes' (as it is, letter for letter), a list
in [brackets] or a table in {braces} (as JSON writes them), or `error: MESSAGE` for a word that
fails. A result that says more (`like 4`, `, when ...`, `(not checked)`) is only read, not run.

DIR is the library (deflang-lib, beside deflang-c, when left out). Every checked example runs in one program; one that fails runs alone.
"""
import json, os, re, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
deflang = os.path.join(here, '..', 'deflang')
package = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, '..', '..', 'deflang-lib'))
named = 'lib'


def value(text):
    """The value a written result stands for, or None when it is not one value."""
    text = text.strip()
    if text.startswith("'") and text.endswith("'") and len(text) > 1:
        return text[1:-1]
    if text in ('True', 'False'):
        return text == 'True'
    if text == 'nothing':
        return {'nothing': True}
    try:
        return json.loads(text)
    except ValueError:
        return None


examples = []  # (file, line, expression, expected, error message or None)
files = []
for root, _, names in os.walk(package):
    if '/.' in root:
        continue
    for name in sorted(names):
        if not name.endswith('.def'):
            continue
        path = os.path.join(root, name)
        files.append(os.path.relpath(path, package)[:-4])
        lines = open(path, encoding='utf-8').read().split('\n')
        for n, line in enumerate(lines):
            found = re.match(r'// Example: (.*)$', line)
            if not found or n + 1 >= len(lines):
                continue
            result = re.match(r'//\s+→ (.*)$', lines[n + 1])
            if not result:
                continue
            said = result.group(1)
            where = (os.path.relpath(path, package), n + 1)
            if said.startswith('error: '):
                examples.append(where + (found.group(1), None, said[7:]))
            elif value(said) is not None or said in ('null',):
                examples.append(where + (found.group(1), value(said), None))

uses = ''.join('use %s/%s\n' % (named, f) for f in sorted(files))
work = tempfile.mkdtemp()
with open(os.path.join(work, 'package.txt'), 'w') as f:
    f.write('needs example.invalid/checked v0.0.0 as %s\nreplace example.invalid/checked => %s\n' % (named, os.path.relpath(package, work)))


def run(lines):
    """What a program of these lines says, and whether it ran."""
    with open(os.path.join(work, 'examples.def'), 'w') as f:
        f.write(uses + ''.join(l + '\n' for l in lines))
    done = subprocess.run([deflang, 'run', 'examples.def'], cwd=work, capture_output=True, text=True,
                          env=dict(os.environ, NO_COLOR='1'))
    return done.stdout, done.stderr, done.returncode == 0


def shown(example):
    return 'say (%s) as json' % example[2]


failed = 0
checked = [e for e in examples if e[4] is None]
said, wrong, ran = run([shown(e) for e in checked])
outputs = said.split('\n')
if not ran or len(outputs) < len(checked):
    outputs = []
    for e in checked:  # one at a time, to find the one that does not run
        one, why, ok = run([shown(e)])
        outputs.append(one.strip() if ok else None)
        if not ok:
            failed += 1
            print('FAILED %s, line %d: %s\n    %s' % (e[0], e[1], e[2], why.strip().replace('\n', '\n    ')))
for e, out in zip(checked, outputs):
    if out is None:
        continue
    try:
        got = json.loads(out)
    except ValueError:
        got = out
    if got != e[3] and not (e[3] == {'nothing': True} and got is None):
        failed += 1
        print('FAILED %s, line %d: %s\n    gives %s, not %s' % (e[0], e[1], e[2], out, json.dumps(e[3], ensure_ascii=False)))
for e in examples:
    if e[4] is None:
        continue
    one, why, ok = run(['say %s' % e[2]])
    if not ok and 'cannot read this line' in why:  # a step, which gives nothing to say
        one, why, ok = run([e[2]])
    if ok or e[4] not in why:
        failed += 1
        print('FAILED %s, line %d: %s\n    should fail with "%s", but %s' % (
            e[0], e[1], e[2], e[4], ('says ' + one.strip()) if ok else why.strip()))

subprocess.run(['rm', '-rf', work])
print('%d examples, %d failed' % (len(examples), failed))
sys.exit(1 if failed else 0)
