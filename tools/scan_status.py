#!/usr/bin/env python3
"""Read-only, allow-listed diagnostics for a local M5 Lab run. No raw lines or paths."""
import argparse
import json
import math
import re
import subprocess
import time
from datetime import datetime
from pathlib import Path

ROOT = Path.home() / 'Library/Application Support/BambuScanM5Lab'
STAGES = {
    'lanchDrawVertices': 'points', 'lanchDrawPolygonMesh': 'mesh',
    'UnpackRenderTarget': 'unpack', 'ClearRenderTarget': 'clear',
    'DeviceRadixSort': 'radix', 'UniqueAgent': 'unique',
    'computeRayCastingKernel': 'raycast', 'computeFieldDataKernel': 'field',
    'insertPointsKernel': 'insert', 'do_rsi': 'kdsearch', 'do_knn': 'kdsearch',
    'deleteOutliersKDKernel': 'kdoutlier', 'filterCudaKDKernel': 'kdfilter',
    'filterKernel': 'smooth',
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


# Only admit the numeric schema emitted by bs_profile.inc. A batch can hold
# many kernels or transfers. GPU intervals on different queues may overlap.
NAMES = ('transfer|insert|field|ray|radix|unique|clear|draw|unpack|kdbuild|kdsearch|kdoutlier|kdfilter|'
         'smooth|mesh|other|mixed')
PROFILE = re.compile(
    r'^\[M5Profile\] stage=(' + NAMES + r') '
    r'ops=[0-9]{1,10} kernels=[0-9]{1,10} encode_ms=([0-9]{1,12}\.[0-9]{4}) '
    r'gpu_ms=(-?[0-9]{1,12}\.[0-9]{4}) wall_ms=([0-9]{1,12}\.[0-9]{4}) error=([01])$', re.M)


SLOW = re.compile(
    r'^\[M5Lab\] slow batch stage=(' + NAMES + r') ops=[0-9]{1,10} gpu_ms=(-?[0-9]{1,12}\.[0-9]) '
    r'wall_ms=([0-9]{1,12}\.[0-9]) scratch_mib=([0-9]{1,9}) clear_mib=([0-9]{1,9}) error=[01]$', re.M)


def slow_summary(engine):
    """Batches over 250 ms. wall far above gpu means paging or queueing, not kernel time."""
    out = {}
    for stage, gpu, wall, scratch, clear in SLOW.findall(engine):
        row = out.setdefault(stage, dict(count=0, gpu_ms=0., wall_ms=0., max_scratch_mib=0, max_clear_mib=0))
        row['count'] += 1
        row['gpu_ms'] = round(row['gpu_ms'] + float(gpu), 1)
        row['wall_ms'] = round(row['wall_ms'] + float(wall), 1)
        row['max_scratch_mib'] = max(row['max_scratch_mib'], int(scratch))
        row['max_clear_mib'] = max(row['max_clear_mib'], int(clear))
    return out


TOTALS = re.compile(r'^\[M5Lab\] totals t=([0-9]{1,12}\.[0-9]{3})(?: thermal=([0-4]))? ws=([0-9]{1,15}) apps=([0-9]{1,15}) busy=([0-9]{1,15})'
                    r'((?: (?:' + NAMES + r')=[0-9]{1,15}/[0-9]{1,15}/[0-9]{1,15})*)$', re.M)


def finish_breakdown(engine, begin, end):
    """Where the last finish went. Counters are cumulative and written about once per second,
    so each edge can be off by a second. gpu_s of different queues may overlap; busy does not."""
    rows = [(float(t), int(ws), int(apps), int(busy),
             {k: tuple(map(int, v.split('/'))) for k, v in (x.split('=') for x in stages.split())}, int(level or 0))
            for t, level, ws, apps, busy, stages in TOTALS.findall(engine)]
    if rows and rows[0][0] > begin and 'bambuscan-engine (arm64) listening on' in engine:
        # The engine did its first work inside this finish: its own counters started at zero.
        rows.insert(0, (begin, rows[0][1], rows[0][2], 0, {}, rows[0][5]))
    first = next((r for r in reversed(rows) if r[0] <= begin), None)
    last = next((r for r in rows if r[0] >= end), None) or (rows[-1] if rows else None)
    # A smaller counter means the engine restarted in between.
    if not first or not last or last[0] <= first[0] or last[3] < first[3]:
        return None
    seconds = lambda i: round(max(0, last[i] - first[i]) / 1000, 2)
    stages = {}
    for name, now in last[4].items():
        old = first[4].get(name, (0, 0, 0))
        if now[0] > old[0]:
            stages[name] = dict(batches=now[0] - old[0], gpu_s=round((now[1] - old[1]) / 1000, 2),
                                wall_s=round((now[2] - old[2]) / 1000, 2))
    # Lines stop while the engine rests, so an old line still holds the counters of the edge itself.
    window = round((last[0] if last[0] - end <= 1.5 else end) - max(first[0], begin - 1), 2)
    thermal = max(r[5] for r in rows if first[0] <= r[0] <= last[0])
    return dict(window_s=window, max_thermal_level=thermal, engine_busy_s=seconds(3), engine_idle_s=round(max(0., window - seconds(3)), 2),
                window_server_gpu_s=seconds(1), other_apps_gpu_s=seconds(2), stages=stages)


def profile_summary(engine):
    buckets = {}
    for stage, enc, gpu, wall, error in PROFILE.findall(engine):
        row = buckets.setdefault(stage, dict(batches=0, errors=0, encode_ms=0., wall_ms=0., samples=[]))
        row['batches'] += 1
        row['errors'] += int(error)
        row['encode_ms'] += float(enc)
        row['wall_ms'] += float(wall)
        if error == '0' and float(gpu) >= 0:
            row['samples'].append(float(gpu))
    for row in buckets.values():
        samples = sorted(row.pop('samples'))
        n = row['gpu_samples'] = len(samples)
        row['encode_ms'] = round(row['encode_ms'], 3)
        row['wall_ms'] = round(row['wall_ms'], 3)
        if samples:
            row['gpu_ms'] = round(sum(samples), 3)
            row['gpu_p50_ms'] = samples[(n-1)//2]
            row['gpu_p95_ms'] = samples[math.ceil(n*.95)-1]
    return buckets


FINISH_TASK = 3  # SubWinProgress task of "finish scan". Wrap, texture and others reuse the same window.


def finish_times(wine, window=None):
    """Last finish cycle in the log window. No timestamps, filenames or project IDs in output.

    The window can receive its completion shortly BEFORE the worker logs success, so a cycle keeps
    both times in any order. Never pair with another task: the user may start one much later.
    Pass a list as window to receive begin and end as epoch seconds; they are not reported.
    """
    cycle, start, finished, shown = {}, None, None, None
    for line in wine.splitlines():
        if not line.startswith('[') or len(line) < 26 or line[24] != ']':
            continue
        if 'Progress Type: 62, Percentage: 0,' in line and 'WorkScan.cpp:ProgressCallback' in line:
            event = 'begin'
        elif 'Finish scan succeeded' in line and 'WorkScan.cpp:FinishScan' in line:
            event = 'finished'
        elif 'completion_received=true' in line and 'SubWinProgress.cpp:OnShowProgress' in line:
            task = re.search(r'\btask=(\d+)', line)
            if task and int(task[1]) != FINISH_TASK:
                continue
            event = 'ui'
        else:
            continue
        try:
            stamp = datetime.strptime(line[1:24], '%Y-%m-%d %H:%M:%S.%f')
        except ValueError:
            continue
        if event == 'begin':
            start, finished, shown, cycle = stamp, None, None, {}
        elif event == 'finished':
            finished, cycle = stamp, {}
            if start and stamp >= start:
                cycle['finish_compute_s'] = round((stamp-start).total_seconds(), 3)
                if window is not None:
                    window[:] = [start.timestamp(), stamp.timestamp()]
            start = None
        elif shown is None:
            shown = stamp
        if finished and shown and 'finish_to_ui_s' not in cycle:
            cycle['finish_to_ui_s'] = max(0., round((shown-finished).total_seconds(), 3))
    return cycle


def report(logs):
    state = events(logs)
    engine = tail(logs / 'engine.log')
    wine = tail(logs / 'wine.log')
    if '[M5Profile]' in engine:
        state['recent_batches'] = profile_summary(engine)
    if '[M5Lab] slow batch' in engine:
        state['slow_batches'] = slow_summary(engine)
    state['kd_stack_ready'] = sorted({int(v) for v in re.findall(r'\[M5Lab\] kd stack ready bytes=(288|1600|1664|2160|10848)\b', engine)})
    state['kd_stack_seen'] = sorted({int(v) for v in re.findall(r'\[M5Lab\] kd stack dispatch bytes=(288|1600|1664|2160|10848)\b', engine)})
    state['native_draw_ready'] = '[M5Lab] native draw ready:' in engine
    state['native_point_seen'] = '[M5Lab] native draw point hit=' in engine
    state['stamp_ready'] = '[M5Lab] point stamp ready' in engine
    state['stamp_seen'] = '[M5Lab] point stamp dispatch hit=' in engine
    state['fusion_stack_ready'] = sorted({int(v) for v in re.findall(r'\[M5Lab\] fusion stack ready bytes=(128|3088)\b', engine)})
    state['fusion_stack_seen'] = sorted({int(v) for v in re.findall(r'\[M5Lab\] fusion stack dispatch bytes=(128|3088)\b', engine)})
    state['memset_stream_fence'] = 'memset=stream-fence' in wine
    state['draw_over_100ms_or_error'] = engine.count('[M5Lab] draw completion')
    window = []
    state.update(finish_times(wine, window))
    breakdown = finish_breakdown(engine, *window) if window else None
    if breakdown:
        state['finish_breakdown'] = breakdown
    state['ui_stops'] = wine.count('UI unresponsive, heartbeat_gap_ms:')
    state['ui_recoveries'] = wine.count('UI recovered, heartbeat_gap_ms:')
    for name, pattern, text in [
        ('kd_table_mib', r'\[M5Lab\] kd table budget mib=(\d+) of \d+', wine),
        ('mesh_limit_mib', r'\[M5Lab\] mesh memory limit_mib=(\d+) used_mib=\d+', wine),
        ('mesh_used_mib', r'\[M5Lab\] mesh memory limit_mib=\d+ used_mib=(\d+)', wine),
        ('swap_excluded_mib', r'\[M5Lab\] mesh memory [^\n]*swap_excluded_mib=(\d+)', wine),
        ('fusion_pool_mib', r'fusion scratch grow need=\d+ capacity=(\d+) MiB', engine),
        ('points', r'\[ScanPointCount\][^\n]*? count=(\d+)', wine),
        ('last_progress_pct', r'Progress Type: \d+, Percentage: (\d+(?:\.\d+)?)', wine),
        ('last_draw_gpu_ms', r'draw completion grid=\d+ wall_ms=[\d.]+ gpu_ms=(\d+(?:\.\d+)?)', engine),
    ]:
        hits = re.findall(pattern, text)
        if hits:
            state[name] = float(hits[-1]) if '.' in hits[-1] else int(hits[-1])
    # Any of these reaches the SDK as "out of memory", usually followed by an exit.
    state['allocation_failures'] = len(re.findall(r'^\[M5Lab\] allocation failed mib=', engine, re.M))
    # 8589930566 is the SDK's "not enough memory" from Mesh.dll (module 2, status -4026).
    state['mesh_memory_errors'] = len(re.findall(r'Mesh\w*:\d+\][^\n]*failed, error: 8589930566', wine, re.I))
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
