#!/usr/bin/env python3
from pathlib import Path
import struct, zlib, hashlib, subprocess, sys

ROOT = Path(__file__).resolve().parents[1]
DIR = ROOT/'tools/test_assets/pbr_fixture'
GEN = ROOT/'tools/test_assets/generate_pbr_fixture.py'
NAMES = ['Fixture_BaseColor.png','Fixture_Normal.png','Fixture_Roughness.png','Fixture_Metallic.png','Fixture_AO.png','Fixture_Height.png','Fixture_Environment.hdr']
GENERATED = NAMES + ['README.txt']


def rgba(path: Path):
    b=path.read_bytes(); assert b[:8] == b'\x89PNG\r\n\x1a\n'
    pos=8; w=h=None; payload=bytearray()
    while pos < len(b):
        n=struct.unpack('>I',b[pos:pos+4])[0]; kind=b[pos+4:pos+8]; data=b[pos+8:pos+8+n]; pos += 12+n
        if kind==b'IHDR': w,h,depth,ctype,_,_,_=struct.unpack('>IIBBBBB',data); assert depth==8 and ctype==6
        elif kind==b'IDAT': payload.extend(data)
        elif kind==b'IEND': break
    raw=zlib.decompress(bytes(payload)); stride=w*4; out=[]; off=0
    for _ in range(h):
        assert raw[off]==0; off += 1; out.append(raw[off:off+stride]); off += stride
    return w,h,out


def validate_fixture() -> None:
    for name in NAMES:
        assert (DIR/name).is_file(), name
    for name in NAMES[:-1]:
        w,h,rows=rgba(DIR/name); assert (w,h)==(256,256)
    # Strong authored patterns: metallic has near-black/near-white bands; height has broad relief;
    # base color contains distinct quadrant centers; normal is not flat.
    _,_,m=rgba(DIR/'Fixture_Metallic.png'); vals=[m[128][x*4] for x in (12,60,108,156,204,252)]; assert min(vals)<16 and max(vals)>240
    _,_,hh=rgba(DIR/'Fixture_Height.png'); vals=[hh[y][x*4] for x,y in ((16,16),(48,16),(80,48),(144,112),(208,208))]; assert max(vals)-min(vals)>80
    _,_,bc=rgba(DIR/'Fixture_BaseColor.png'); centers=[tuple(bc[y][x*4:x*4+3]) for x,y in ((70,70),(198,70),(70,198),(198,198))]; assert len(set(centers))==4
    _,_,nm=rgba(DIR/'Fixture_Normal.png'); assert nm[128][32*4:32*4+3] != nm[128][224*4:224*4+3]
    hdr=(DIR/'Fixture_Environment.hdr').read_bytes(); assert b'FORMAT=32-bit_rle_rgbe' in hdr and b'-Y 64 +X 128' in hdr


# Validate the checked-in fixture itself first.  Then test determinism by comparing
# two consecutive generations made by the *same* Python/zlib runtime.  Comparing
# checked-in compressed PNG bytes to a regeneration is not portable: zlib versions
# are allowed to emit different valid DEFLATE streams for identical pixels.
validate_fixture()
original={name:(DIR/name).read_bytes() for name in GENERATED if (DIR/name).is_file()}
try:
    subprocess.run([sys.executable,str(GEN)],check=True,stdout=subprocess.DEVNULL)
    first={n:hashlib.sha256((DIR/n).read_bytes()).hexdigest() for n in NAMES}
    validate_fixture()
    subprocess.run([sys.executable,str(GEN)],check=True,stdout=subprocess.DEVNULL)
    second={n:hashlib.sha256((DIR/n).read_bytes()).hexdigest() for n in NAMES}
    changed=[n for n in NAMES if first[n] != second[n]]
    assert not changed, f'fixture generator changes output between consecutive runs: {changed}'
    validate_fixture()
finally:
    for name,data in original.items():
        (DIR/name).write_bytes(data)

print('PASS: deterministic PBR fixture patterns + environment')
