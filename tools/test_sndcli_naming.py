#!/usr/bin/env python3
"""Smoke test: python tools/test_sndcli_naming.py PATH_TO_SNDCLI"""
import io
import struct
import subprocess
import sys
import wave
from pathlib import Path
from tempfile import TemporaryDirectory


cli = Path(sys.argv[1]).resolve()
scratch = Path('build/tmp')
scratch.mkdir(parents=True, exist_ok=True)
with TemporaryDirectory(dir=scratch) as temp:
    work = Path(temp).resolve()
    banks = work / 'banks'
    banks.mkdir()
    source = banks / 'test.snd'
    legacy = banks / 'z.test.snd'
    optimized = banks / 'opt.test.snd'

    pcm = io.BytesIO()
    with wave.open(pcm, 'wb') as wav:
        wav.setparams((1, 2, 22050, 0, 'NONE', 'not compressed'))
        wav.writeframes(b'\0\0' * 22050)
    payload = pcm.getvalue()
    bank = (struct.pack('<12sHHII488x', b'ElecbyteSnd', 1, 0, 1, 512)
            + struct.pack('<IIII', 0, len(payload), 7, 13) + payload)
    source.write_bytes(bank)
    legacy.write_bytes(bank)

    def convert():
        run = subprocess.run([cli, 'banks', '-r', '-t', '0.30'], cwd=work,
                             capture_output=True, timeout=30)
        assert run.returncode == 0, (run.stdout, run.stderr)
        assert sorted(p.name for p in banks.iterdir()) == ['opt.test.snd', 'test.snd', 'z.test.snd']
        assert source.read_bytes() == legacy.read_bytes() == bank

    convert()
    result = optimized.read_bytes()
    assert len(result) < len(bank)
    _, size, group, number = struct.unpack_from('<IIII', result, 512)
    assert (group, number) == (7, 13)
    assert size == len(result) - 528 and result[528:532] == b'OggS'
    convert()  # No double prefix; existing output is left alone.
    assert optimized.read_bytes() == result
