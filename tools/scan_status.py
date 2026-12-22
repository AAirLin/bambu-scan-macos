#!/usr/bin/env python3
"""Read-only, allow-listed diagnostics for a local M5 Lab run. No raw lines or paths."""
import argparse
import json
import re
import subprocess
import time
from pathlib import Path

ROOT = Path.home() / 'Library/Application Support/BambuScanM5Lab'
STAGES = {
    'lanchDrawVertices': 'points', 'lanchDrawPolygonMesh': 'mesh',
    'UnpackRenderTarget': 'unpack', 'ClearRenderTarget': 'clear',
    'DeviceRadixSort': 'radix', 'UniqueAgent': 'unique',
    'computeRayCastingKernel': 'raycast', 'computeFieldDataKernel': 'field',
    'insertPointsKernel': 'insert',
}


def tail(file, size=4 << 20):
    try:
        with file.open('rb') as f:
            f.seek(max(0, f.seek(0, 2) - size))
            return f.read(size).decode('utf-8', errors='replace')
    except OSError:
        return ''


def active():
    pid = tail(ROOT / 'Run/engine.pid', 32).strip()
    if not (pid.isascii() and pid.isdecimal()):
        return False
    process = subprocess.run(['ps', '-p', pid, '-o', 'comm='], capture_output=True, text=True)
    return Path(process.stdout.strip()).name == 'bambuscan-engine'


def events(logs):
    # Fixed-width mmap ring: reconstruct order, ignoring torn or incomplete rows.
    data = tail(logs / 'metal-bridge.log', 512 * 256)
    rows = []
    for row in data.splitlines():
        m = re.fullmatch(r'(\d{12}) t=\d+ (kernel|begin|end) (.*)', row)
        if m and len(row) == 255:
            rows.append((int(m[1]), m[2], m[3]))
    rows.sort()
    result = {'seq': rows[-1][0] if rows else None}
    for _, kind, detail in reversed(rows):
        if kind == 'kernel':
            result['last_kernel'] = next((s for key, s in STAGES.items() if key in detail), 'other')
            break
    return result


def report(logs):
    state = events(logs)
    engine = tail(logs / 'engine.log')
    wine = tail(logs / 'wine.log')
    state['native_draw_ready'] = '[M5Lab] native draw ready:' in engine
    state['native_point_seen'] = '[M5Lab] native draw point hit=' in engine
    state['memset_stream_fence'] = 'memset=stream-fence' in wine
    state['draw_over_100ms_or_error'] = engine.count('[M5Lab] draw completion')
    state['ui_stops'] = wine.count('UI unresponsive, heartbeat_gap_ms:')
    state['ui_recoveries'] = wine.count('UI recovered, heartbeat_gap_ms:')
    for name, pattern, text in [
        ('fusion_pool_mib', r'fusion scratch grow need=\d+ capacity=(\d+) MiB', engine),
        ('points', r'\[ScanPointCount\][^\n]*? count=(\d+)', wine),
        ('last_progress_pct', r'Progress Type: \d+, Percentage: (\d+(?:\.\d+)?)', wine),
        ('last_draw_gpu_ms', r'draw completion grid=\d+ wall_ms=[\d.]+ gpu_ms=(\d+(?:\.\d+)?)', engine),
    ]:
        hits = re.findall(pattern, text)
        if hits:
            state[name] = float(hits[-1]) if '.' in hits[-1] else int(hits[-1])
    fences = re.findall(r'\[M5Lab\] Metal fence ms=(\d+) error=\d+', wine)
    if fences:
        state['max_logged_fence_ms'] = max(map(int, fences))
    return state


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seconds', type=int, default=3, choices=range(61), metavar='0-60')
    args = parser.parse_args()
    logs = ROOT / 'Logs'
    start = events(logs)['seq'] if active() else None
    if start is not None and args.seconds:
        time.sleep(args.seconds)
    sample = report(logs)
    sample['engine_running'] = active()
    if sample['engine_running'] and start is not None and args.seconds and sample['seq'] is not None:
        delta = sample['seq'] - start
        sample['sample_seconds'] = args.seconds
        sample['bridge_events'] = delta if 0 <= delta else None
    print(json.dumps(sample, indent=2, sort_keys=True))
