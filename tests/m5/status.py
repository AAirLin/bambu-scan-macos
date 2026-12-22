import json
import sys
import tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from scan_status import report, finish_times

cycle = ('[2026-12-21 23:59:55.100] [WorkScan.cpp:ProgressCallback:1] Progress Type: 62, Percentage: 0,\n'
         '[2026-12-22 00:00:10.200] [WorkScan.cpp:FinishScan:2] Finish scan succeeded\n'
         '[2026-12-22 00:00:12.350] [SubWinProgress.cpp:OnShowProgress:3] completion_received=true\n')
assert finish_times(cycle) == dict(finish_compute_s=15.1, finish_to_ui_s=2.15)
assert finish_times(cycle.split('\n', 1)[1]) == dict(finish_to_ui_s=2.15)
assert finish_times(cycle + cycle.split('\n', 1)[0]) == {}
assert finish_times(cycle.replace('2026-12-22', '2026-13-22')) == {}

with tempfile.TemporaryDirectory() as root:
    logs = Path(root)
    assert report(logs)['seq'] is None
    (logs/'metal-bridge.log').write_text(''.join(s.ljust(255)+'\n' for s in [
        '000000000514 t=212 end cmd=35 us=38 rc=0',
        '000000000513 t=211 kernel stream=1 computeRayCastingKernel',
        '000000000003 t=1 kernel stream=2 lanchDrawVertices',
        '000000000515 partial',
    ]))
    (logs/'engine.log').write_text('[M5Lab] native draw ready: hidden\n[M5Lab] fusion scratch grow need=12 capacity=32 MiB\n')
    (logs/'wine.log').write_text('[ScanPointCount] source=hidden count=1000003\nProgress Type: 12, Percentage: 26.25\n[M5Lab] Metal fence ms=2000 error=0\n')
    result = report(logs)
    assert result['seq'] == 514 and result['last_kernel'] == 'raycast'
    assert result['points'] == 1000003 and result['last_progress_pct'] == 26.25
    assert result['fusion_pool_mib'] == 32 and result['max_logged_fence_ms'] == 2000
    assert result['native_draw_ready'] and not result['native_point_seen']
    assert not result['stamp_seen'] and not result['fusion_stack_seen']
    (logs/'engine.log').write_text('[M5Lab] point stamp ready\n[M5Lab] point stamp dispatch hit=1\n'
                                    '[M5Lab] fusion stack ready bytes=128\n[M5Lab] fusion stack ready bytes=3088\n'
                                    '[M5Lab] fusion stack dispatch bytes=3088\n[M5Lab] fusion stack ready bytes=4096 hidden\n')
    result=report(logs)
    assert result['stamp_ready'] and result['stamp_seen']
    assert result['fusion_stack_ready']==[128,3088] and result['fusion_stack_seen']==[3088]
    with (logs/'engine.log').open('a') as log:
        for stage, gpu, error in [('ray',1,0),('ray',6,0),('ray',9,1),('mixed',-1,0),('hidden',1,0)]:
            log.write(f'[M5Profile] stage={stage} ops=1 kernels=1 encode_ms=0.0100 gpu_ms={gpu}.0000 wall_ms=9.0000 error={error}\n')
    result = report(logs)
    batches = result['recent_batches']
    assert set(batches) == {'ray','mixed'} and 'gpu_ms' not in batches['mixed']
    assert batches['ray'] == dict(batches=3, errors=1, gpu_samples=2, encode_ms=.03,
                                  wall_ms=27., gpu_ms=7., gpu_p50_ms=1., gpu_p95_ms=6.)
    assert 'hidden' not in json.dumps(result)
    print('PASS status: empty log, ring wrap, torn row, batch profile and privacy filter')
