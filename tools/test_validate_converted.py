#!/usr/bin/env python3
"""Smoke test: python tools/test_validate_converted.py PATH_TO_VALIDATE"""
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


cli = Path(sys.argv[1]).resolve()
scratch = Path('build/tmp')
scratch.mkdir(parents=True, exist_ok=True)
with TemporaryDirectory(dir=scratch) as temp:
    pack = Path(temp).resolve()

    def put(path, text=''):
        file = pack / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding='ascii')

    def validate(*flags, expected=0):
        run = subprocess.run([cli, *flags, '--out', 'report.txt'], cwd=pack,
                             capture_output=True, timeout=30)
        assert run.returncode == expected, (run.stdout, run.stderr)
        return (pack / 'report.txt').read_text(encoding='ascii')

    put('data/mugen.cfg', '[Options]\nmotif = data/system.def\n')
    put('data/system.def', '[Files]\nselect = select.def\n')
    put('data/select.def', '[Characters]\ntest\n[ExtraStages]\nstages/test.def\n')
    char = 'chars/test/test.def'
    stage = 'stages/test.def'
    put(char, '[Files]\nsound = media/test.snd\nsprite = media/test.sff\n')
    put(stage, '[BGDef]\nspr = stages/test.sff\n[Other]\nspr = missing.sff\n')
    for name in ('chars/test/media/test.snd', 'chars/test/media/z.test.snd',
                 'chars/test/media/opt.test.snd', 'chars/test/media/test.sff',
                 'chars/test/media/opt.test.sff',
                 'stages/test.sff', 'stages/opt.test.sff'):
        put(name)

    originals = {name: (pack / name).read_bytes() for name in (char, stage)}
    report = validate('--quiet', '--fix')
    assert report.count('[CONVERTED SIBLING:') == 4, report
    assert 'converted  3 ' in report, report  # two sound siblings, one reference
    for name in ('stages/opt.test.sff', 'chars/test/media/opt.test.snd',
                 'chars/test/media/z.test.snd'):
        assert name + '; not selected' in report, report
    for name, content in originals.items():
        assert (pack / name).read_bytes() == content
        assert not (pack / (name + '.bak')).exists()

    (pack / 'stages/test.sff').unlink()
    report = validate('--quiet', expected=1)
    assert 'stages/opt.test.sff; not selected' in report, report
    assert 'spr = stages/test.sff [NOT FOUND]' in report, report

    put(stage, '[BGDef]\nspr = stages/opt.test.sff\n')
    put('stages/opt.opt.test.sff')
    report = validate('--quiet')
    assert report.count('[CONVERTED SIBLING:') == 3, report
    assert 'opt.opt.' not in report, report
    (pack / 'stages/opt.test.sff').unlink()
    report = validate('--quiet', expected=1)
    assert 'spr = stages/opt.test.sff [NOT FOUND]' in report, report
    put('stages/opt.test.sff')

    (pack / 'chars/test/media/test.snd').unlink()
    report = validate('--quiet', expected=1)
    assert 'sound = media/test.snd [NOT FOUND]' in report, report
    for name in ('opt.test.snd', 'z.test.snd'):
        assert name + '; not selected' in report, report
    for name in ('opt.test.snd', 'z.test.snd'):
        put(char, f'[Files]\nsound = media/{name}\nsprite = media/test.sff\n')
        put(f'chars/test/media/opt.{name}')
        report = validate('--quiet')
        assert report.count('[CONVERTED SIBLING:') == 1, report
        assert 'opt.' + name not in report, report
