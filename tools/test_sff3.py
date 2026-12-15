"""Exercise the standalone converter with deterministic legacy archives.

Usage: python tools/test_sff3.py PATH/TO/sffcli [legacy.sff ...]
All fixtures are created and removed under build/tmp.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile


def archive(path):
    """Two indexed palettes, a link with an override, RGB, RGBA and a wide page."""
    colors = bytes(v for i in range(256) for v in (i, 255-i, i//2, 255 if i else 0))
    alt = bytes(v for i in range(256) for v in (i//2, i, 255-i, 255 if i else 0))
    images = [bytes([0, 1, 2, 1, 0, 2]), b'', bytes(range(18)), bytes(range(24)),
              bytes([17])*1031, bytes([2, 0, 1, 1, 2, 0])]
    sprites = [(9000,0,3,2,8,0), (9000,1,3,2,8,1), (4,2,3,2,24,65535),
               (4,3,3,2,32,65535), (4,4,1031,1,8,2), (9000,0,3,2,8,0)]
    palettes = [(1,1,256,0,0,1024), (1,2,256,0,1024,1024), (1,3,256,0,0,0)]
    head = bytearray(512)
    head[:12] = b'ElecbyteSpr\0'
    struct.pack_into('<I', head, 12, 0x02000100)
    struct.pack_into('<I', head, 24, 0x02000100)
    palat = 512 + len(sprites)*28
    ldata = palat + len(palettes)*16
    data = bytearray(colors + alt)
    nodes = bytearray()
    for i, (group,num,w,h,depth,pal) in enumerate(sprites):
        img = images[i]
        nodes.extend(struct.pack('<HHHHhhHBBIIHH',group,num,w,h,-i,i,0,0,depth,len(data),len(img),pal,0))
        data.extend(img)
    struct.pack_into('<8I', head,36,512,len(sprites),palat,len(palettes),ldata,len(data),ldata+len(data),0)
    path.write_bytes(head + nodes + b''.join(struct.pack('<HHHHII', *p) for p in palettes) + data)


def run(cli, *args, success=True, warning=None):
    p = subprocess.run([cli, *args], capture_output=True, timeout=60)
    assert (p.returncode == 0) == success, (args, p.stderr)
    if warning is not None:
        assert b'warning:' in p.stderr and warning in p.stderr, (args, p.stderr)
    return p.stdout


def compare(cli, source):
    atlas = source.with_name('atlas.' + source.name)
    run(cli, '--atlas', '--allow-larger', source)
    saved = atlas.read_bytes()
    run(cli, '--atlas', '--allow-larger', source, success=False)
    assert atlas.read_bytes() == saved
    run(cli, '--atlas', atlas, success=False)
    assert not atlas.with_name('atlas.' + atlas.name).exists()
    run(cli, atlas)
    for p in (source, atlas):
        run(cli, '--export', p)
    def files(p):
        return {f.name: f.read_bytes() for f in p.with_suffix('').glob('*.png')}
    actual = files(atlas)
    assert actual and actual == files(source)
    print(source.name, len(actual), 'identical PNGs')
    atlas.unlink()
    run(cli, '--atlas', '--allow-larger', source)
    assert atlas.read_bytes() == saved
    return atlas


def check_legacy_lengths(cli, directory):
    # Old indexed banks can write the decoded extent in bits. Exercise all
    # three packet codecs, with identical canonical byte-prefixed fixtures.
    palette = bytes([0, 0, 0, 0, 255, 255, 255, 255])
    packets = [(2, 8, bytes([0x40 | 30, 1])),
               (3, 5, bytes([29, 0x80, 1])),
               (4, 5, bytes([0, 1, 22]))]
    data = bytearray(palette)
    nodes = bytearray()
    offsets = []
    for i, (codec, depth, payload) in enumerate(packets):
        offsets.append(len(data))
        data.extend(struct.pack('<I', 30) + payload)
        nodes.extend(struct.pack('<HHHHhhHBBIIHH', 0, i, 30, 1, 0, 0, 0, codec,
                                 depth, offsets[-1], len(payload) + 4, 0, 0))
    palat = 512 + len(nodes)
    ldata = palat + 16
    head = bytearray(512)
    head[:12] = b'ElecbyteSpr\0'
    struct.pack_into('<I', head, 12, 0x02000000)
    struct.pack_into('<I', head, 24, 0x02000000)
    struct.pack_into('<8I', head, 36, 512, len(packets), palat, 1, ldata,
                     len(data), ldata + len(data), 0)
    canonical = bytes(head + nodes + struct.pack('<HHHHII', 1, 1, 2, 0, 0, len(palette)) + data)
    legacy = bytearray(canonical)
    for offset in offsets:
        struct.pack_into('<I', legacy, ldata + offset, 30 * 8)
    reference = directory / 'byte-prefix.sff'
    original = directory / 'bit-prefix.sff'
    reference.write_bytes(canonical)
    original.write_bytes(legacy)
    repacked = directory / 'opt.bit-prefix.sff'
    run(cli, '--optimize', original, warning=b'output is larger')
    assert not repacked.exists() and original.read_bytes() == legacy
    batch = directory / 'oversize-batch'
    batch.mkdir()
    (batch / original.name).write_bytes(legacy)
    summary = run(cli, '--optimize', batch, warning=b'output is larger')
    assert b'1 file processed, 1 skipped, 0 failed' in summary
    assert not (batch / repacked.name).exists()
    run(cli, '--optimize', '--allow-larger', original, warning=b'kept because of --allow-larger')

    def exported(path):
        run(cli, '--export', path)
        return {p.name: p.read_bytes() for p in path.with_suffix('').glob('*.png')}

    expected = exported(reference)
    assert len(expected) == len(packets)
    assert exported(original) == exported(repacked) == expected
    output = repacked.read_bytes()
    sprite_records = struct.unpack_from('<I', output, 36)[0]
    output_ldata = struct.unpack_from('<I', output, 52)[0]
    assert output[sprite_records + 14] == 13  # repeated pixels encode as LZ4
    payload = output_ldata + struct.unpack_from('<I', output, sprite_records + 16)[0]
    assert struct.unpack_from('<I', output, payload)[0] == 30

    bad = directory / 'bad-prefix.sff'
    # Wrong units, wrong decoded extent, and an attempted bit prefix on LZ4.
    for blob, index, replacement in [(legacy, ldata + offsets[0], struct.pack('<I', 30 * 7)),
                                      (legacy, ldata + offsets[0] + 4, bytes([0x40 | 31])),
                                      (output, payload, struct.pack('<I', 30 * 8))]:
        damaged = bytearray(blob)
        damaged[index:index + len(replacement)] = replacement
        bad.write_bytes(damaged)
        run(cli, '--optimize', bad, success=False)
        assert not (directory / 'opt.bad-prefix.sff').exists()


def check_signed_v1(cli, directory):
    source = directory / 'signed-v1.sff'
    head = bytearray(512)
    head[:12] = b'ElecbyteSpr\0'
    struct.pack_into('<5I', head, 12, 0x01000100, 1, 1, 512, 32)
    pcx = bytearray(128)
    pcx[:4] = bytes([10, 5, 1, 8])
    struct.pack_into('<H', pcx, 8, 1)  # 2x1 indexed sprite
    pcx[19:22] = bytes([255, 255, 255])
    pcx[65] = 1
    struct.pack_into('<H', pcx, 66, 2)
    pcx.extend(bytes([0, 1]))
    node = bytearray(32)
    struct.pack_into('<IIhhhh', node, 0, 0, len(pcx), 0, 0, 1, -9981)
    source.write_bytes(head + node + pcx)
    run(cli, '--optimize', source, warning=b'signed sprite ID 1,-9981')
    assert not source.with_name('opt.' + source.name).exists()
    run(cli, '--atlas', source, warning=b'output is larger')
    assert not source.with_name('atlas.' + source.name).exists()
    assert source.read_bytes() == head + node + pcx
    atlas = compare(cli, source)
    blob = atlas.read_bytes()
    table = struct.unpack_from('<I', blob, 36)[0]
    assert struct.unpack_from('<ii', blob, table) == (1, -9981)

    unsigned = directory / 'representable-v1.sff'
    struct.pack_into('<h', node, 14, 9981)
    unsigned.write_bytes(head + node + pcx)
    run(cli, '--optimize', '--allow-larger', unsigned,
        warning=b'signed SFF v1 sprite IDs written as unsigned')
    repacked = unsigned.with_name('opt.' + unsigned.name)
    v2 = repacked.read_bytes()
    table = struct.unpack_from('<I', v2, 36)[0]
    assert struct.unpack_from('<HH', v2, table) == (1, 9981)
    run(cli, '--atlas', '--allow-larger', repacked,
        warning=b'unsigned SFF v2 sprite IDs written as signed')


def main():
    cli = Path(sys.argv[1]).resolve()
    scratch = Path(__file__).resolve().parents[1] / 'build' / 'tmp'
    scratch.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=scratch) as d:
        d = Path(d)
        check_legacy_lengths(cli, d)
        check_signed_v1(cli, d)
        source = d / 'fixture.sff'
        archive(source)
        atlas = compare(cli, source)
        blob = atlas.read_bytes()
        st, n, pt, npal, at, pages, data = struct.unpack_from('<7I', blob, 36)
        assert n == 6 and npal == 3 and pages == 4
        assert struct.unpack_from('<III', blob, st+40+20) == (1,1,0)
        assert struct.unpack_from('<I',blob,st+4*40+32)[0] != struct.unpack_from('<I',blob,st+32)[0]
        # Bad link, out-of-page rectangle, invalid codec, overflowing payload and truncation.
        for offset, value in [(st+40+28,1), (st+36,0xffffffff), (at+12,17), (at+16,0xffffffff)]:
            bad = bytearray(blob)
            struct.pack_into('<I', bad, offset, value)
            path = d/'bad.sff'
            path.write_bytes(bad)
            run(cli, path, success=False)
        path.write_bytes(blob[:-1])
        run(cli, '--export', path, success=False)
        assert not path.with_suffix('').exists()
        v200 = d / 'legacy200.sff'
        legacy_bytes = bytearray(source.read_bytes())
        for offset in (12, 24):
            struct.pack_into('<I', legacy_bytes, offset, 0x02000000)
        v200.write_bytes(legacy_bytes)
        converted200 = compare(cli, v200)
        # Invoke the optional production-loader probe on loose and ZIP members.
        engine = os.environ.get('SFF3_ENGINE_PROBE')
        if engine:
            run(engine, v200, converted200)
            for case,legacy,side in [('both',True,blob),('only',False,blob),('fallback',True,b'bad')]:
                sub = d/case
                sub.mkdir()
                if legacy:
                    (sub/source.name).write_bytes(source.read_bytes())
                (sub/atlas.name).write_bytes(side)
                zpath = sub/'char.zip'
                with zipfile.ZipFile(zpath,'w',zipfile.ZIP_DEFLATED) as z:
                    z.writestr('char.def', '[Files]\n')
                    for f in sub.glob('*.sff'):
                        z.write(f, 'assets/'+f.name)
                run(engine, source, sub/source.name, zpath, case)
        for i, name in enumerate(sys.argv[2:]):
            path = d / ('sample%d.sff' % i)
            path.write_bytes(Path(name).read_bytes())
            converted = compare(cli, path)
            if engine:
                run(engine, path, converted)


if __name__ == '__main__':
    main()
