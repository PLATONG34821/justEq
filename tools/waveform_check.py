#!/usr/bin/env python3
"""Real-DAW check: renders justEq inside Tracktion Waveform (14+) with its headless renderer.

Builds a Waveform edit with a dry track and justEq tracks (VST3 and AU) in several modes, each with its plug-in
state saved the way hosts store it, renders every track to its own file, and checks against the dry track:
  - Waveform compensates justEq's reported latency exactly (output lines up with the dry track at zero offset)
  - the saved state is restored (a +6 dB bell at 80 Hz measures +6 dB)
  - flat settings stay transparent

Usage: tools/waveform_check.py <justeq_daw_test binary> [work_dir]
Waveform only hosts plug-ins it has scanned: if justEq is missing from its plug-in list, this adds the two
entries a scan would add (after backing the list up next to it as *.before-justEq.bak).
"""
import math, os, random, re, struct, subprocess, sys
from xml.sax.saxutils import escape as xml_escape

WAVEFORM = "/Applications/Waveform 14.app/Contents/MacOS/Waveform 14"
KNOWN = os.path.expanduser("~/Library/Application Support/Tracktion/Waveform/knownPluginList64.settings")
SR, SECS = 48000, 6.0

EDIT_HEAD = """<?xml version="1.0" encoding="UTF-8"?>

<EDIT appVersion="Waveform 14.1.24" projectID="" creationTime="0" timecodeFormat="seconds">
  <TRANSPORT endToEnd="1" position="0.0" start="0.0" loopPoint1="0.0" loopPoint2="6.0" looping="0"/>
  <TEMPOSEQUENCE>
    <TEMPO startBeat="0.0" bpm="120.0" curve="1.0"/>
    <TIMESIG numerator="4" denominator="4" startBeat="0.0"/>
  </TEMPOSEQUENCE>
  <MASTERVOLUME>
    <PLUGIN type="volume" id="1001" enabled="1"/>
  </MASTERVOLUME>
  <MASTERTRACK id="1002"/>
"""


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def write_test_wav(path):
    random.seed(7)
    parts = [(40.0 * 400.0 ** random.random(), random.random() * 2 * math.pi) for _ in range(24)]
    frames = bytearray()
    for i in range(int(SR * SECS)):
        t = i / SR
        env = math.sin(math.pi * math.fmod(t, 0.3) / 0.3) ** 2
        v = 0.04 * env * sum(math.sin(2 * math.pi * f * t + ph) for f, ph in parts) + 0.15 * math.sin(2 * math.pi * 80.0 * t)
        frames += struct.pack('<ff', v, v)
    hdr = b'RIFF' + struct.pack('<I', 36 + len(frames)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 3, 2, SR, SR * 8, 8, 32) \
        + b'data' + struct.pack('<I', len(frames))
    with open(path, 'wb') as f:
        f.write(hdr + frames)


def read_wav_left(path):
    with open(path, 'rb') as f:
        b = f.read()
    i, fmt = 12, None
    while i + 8 <= len(b):
        cid, sz = b[i:i + 4], struct.unpack('<I', b[i + 4:i + 8])[0]
        if i + 8 + sz > len(b):
            raise ValueError('truncated WAV chunk in ' + path)
        if cid == b'fmt ' and sz >= 16:
            fmt = struct.unpack('<HHIIHH', b[i + 8:i + 24])
        if cid == b'data':
            if fmt is None or fmt[1] == 0:
                raise ValueError('missing or invalid fmt chunk in ' + path)
            d = b[i + 8:i + 8 + sz]
            assert fmt[0] == 3 and fmt[5] == 32, 'expected 32-bit float'
            return struct.unpack('<%df' % (len(d) // 4), d)[0::fmt[1]]
        i += 8 + sz + (sz & 1)
    raise ValueError('missing data chunk in ' + path)


def tone_amp(x, f, a, b):
    re_ = sum(x[i] * math.cos(2 * math.pi * f * i / SR) for i in range(a, b))
    im = sum(x[i] * math.sin(2 * math.pi * f * i / SR) for i in range(a, b))
    return 2 * math.hypot(re_, im) / (b - a)


def main():
    if len(sys.argv) < 2:
        print('Usage: waveform_check.py <justeq_daw_test binary> [work_dir]', file=sys.stderr)
        return 2
    host = sys.argv[1]
    work = sys.argv[2] if len(sys.argv) > 2 else os.path.abspath('waveform_check')
    if not os.path.exists(WAVEFORM):
        print('Waveform 14 not installed; skipping'); return 0
    os.makedirs(os.path.join(work, 'out'), exist_ok=True)

    descs = {}
    desc_res = run([host, '--describe'])
    if desc_res.returncode != 0:
        print(desc_res.stderr); return 1
    for line in desc_res.stdout.splitlines():
        m = re.search(r'<PLUGIN .*?/>', line)
        if m:
            fmt_m = re.search(r'format="([^"]+)"', m.group(0))
            if fmt_m:
                descs[fmt_m.group(1)] = m.group(0)
    with open(KNOWN, encoding='utf-8', newline='') as f:
        known = f.read()
    if 'name="justEq"' not in known:
        with open(KNOWN + '.before-justEq.bak', 'w', encoding='utf-8', newline='') as f:
            f.write(known)
        nl = '\r\n' if '\r\n' in known else '\n'
        known = known.replace('</KNOWNPLUGINS>', ''.join('  ' + d + nl for d in descs.values()) + '</KNOWNPLUGINS>', 1)
        with open(KNOWN, 'w', encoding='utf-8', newline='') as f:
            f.write(known)
        print('Registered justEq in Waveform\'s plug-in list (backup: %s.before-justEq.bak)' % KNOWN)

    wav = os.path.join(work, 'test.wav')
    wav_attr = xml_escape(wav, {'"': '&quot;'})
    write_test_wav(wav)
    tracks = [('dry', None, None), ('vst3_lin', 'VST3', 'lin'), ('au_lin', 'AudioUnit', 'lin'), ('vst3_np', 'VST3', 'np'),
              ('au_spectral', 'AudioUnit', 'spectral'), ('vst3_linbell', 'VST3', 'linbell'), ('au_linbell', 'AudioUnit', 'linbell'),
              ('au_linhigh', 'AudioUnit', 'linhigh')]
    nid = [2000]

    def newid():
        nid[0] += 1
        return nid[0]

    body, latency = [], {}
    for name, fmt, setup in tracks:
        plug = ''
        if fmt:
            if fmt not in descs:
                print(f'FAILED: {fmt} descriptor missing from --describe', file=sys.stderr)
                return 1
            st_res = run([host, '--state', 'AU' if fmt == 'AudioUnit' else 'VST3', setup])
            if st_res.returncode != 0:
                print(st_res.stderr); return 1
            lat, state = st_res.stdout.split()
            latency[name] = int(lat)
            d = descs[fmt]
            attr = lambda k: re.search(k + r'="([^"]*)"', d).group(1)
            plug = (f'    <PLUGIN type="vst" uniqueId="{attr("uniqueId")}" uid="{attr("uid")}" filename="{attr("file")}" name="justEq"'
                    f' manufacturer="just" id="{newid()}" enabled="1" programNum="-1" state="{state}">\n'
                    f'      <MODIFIERASSIGNMENTS/>\n    </PLUGIN>\n')
        body.append(
            f'  <TRACK id="{newid()}" name="{name}" height="60" mute="0" solo="0">\n    <MODIFIERS/>\n    <CLIPSLOTS/>\n'
            f'    <AUDIOCLIP name="{name}" start="0.0" length="{SECS}" offset="0.0" id="{newid()}" source="{wav_attr}" sync="0"'
            f' elastiqueMode="0" pan="0.0" proxyAllowed="0" resamplingQuality="lagrange">\n'
            f'      <LOOPINFO numBeats="12" denominator="4" numerator="4" oneShot="0" bpm="0" rootNote="-1" inMarker="0" outMarker="-1"/>\n'
            f'      <AUTOMATIONCURVES/>\n    </AUDIOCLIP>\n{plug}'
            f'    <PLUGIN type="volume" id="{newid()}" enabled="1"/>\n'
            f'    <OUTPUTDEVICES>\n      <DEVICE name="(default audio output)"/>\n    </OUTPUTDEVICES>\n  </TRACK>\n')
    edit = os.path.join(work, 'justEq check.tracktionedit')
    with open(edit, 'w', encoding='utf-8') as f:
        f.write(EDIT_HEAD + ''.join(body) + '</EDIT>\n')

    r = run([WAVEFORM, 'render', edit, '-o', os.path.join(work, 'out'), '--separate-files', '--format', 'wav',
             '--sample-rate', str(SR), '--bit-depth', '32', '--no-tails', '--start', '0', '--end', str(SECS), '--force'])
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:]); print('FAILED: Waveform render exit %d' % r.returncode); return 1

    dry = read_wav_left(os.path.join(work, 'out', 'dry.wav'))
    failures = 0
    for name, fmt, setup in tracks[1:]:
        x = read_wav_left(os.path.join(work, 'out', name + '.wav'))
        a, b = 100000, 160000
        best = min(((lag, max(abs(x[i] - dry[i - lag]) for i in range(a, b, 7)))
                    for lag in sorted({0, latency[name], -latency[name], *range(-40, 41)})), key=lambda e: e[1])
        g80 = 20 * math.log10(tone_amp(x, 80, 96000, 192000) / tone_amp(dry, 80, 96000, 192000))
        expect_bell = setup == 'linbell'
        ok = best[0] == 0 and (abs(g80 - 6.0) < 0.1 if expect_bell else (best[1] < 1e-5 and abs(g80) < 0.01))
        failures += 0 if ok else 1
        print('  [%s] %-13s %-9s latency %5d smp: Waveform output offset %d smp, residual %.1e, 80 Hz %+.2f dB'
              % ('ok' if ok else 'FAIL', name, fmt, latency[name], best[0], best[1], g80))
    print('ALL PASSED' if failures == 0 else '%d FAILED' % failures)
    return 0 if failures == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
