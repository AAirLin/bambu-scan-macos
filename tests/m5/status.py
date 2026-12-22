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
# Observed order: the window completes 354 ms before the worker logs success, then
# the user starts a wrap (task 4) 40 s later. That is not a 45 s UI stall.
ui = '[2026-12-22 %s] [SubWinProgress.cpp:OnShowProgress:435] [ProgressState] task=%d, raw=100, completion_received=true\n'
early = (cycle.splitlines(True)[0] + ui % ('00:00:09.846', 3) + cycle.splitlines(True)[1])
wrap = ui % ('00:00:55.506', 4)
assert finish_times(early + wrap) == dict(finish_compute_s=15.1, finish_to_ui_s=0.)
assert finish_times(''.join(cycle.splitlines(True)[:2]) + wrap) == dict(finish_compute_s=15.1)
assert finish_times(''.join(cycle.splitlines(True)[:2]) + ui % ('00:01:15.200', 3)) == dict(finish_compute_s=15.1, finish_to_ui_s=65.)
assert finish_times(ui % ('00:00:01.000', 3) + cycle) == dict(finish_compute_s=15.1, finish_to_ui_s=2.15)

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
    (logs/'wine.log').write_text('[ScanPointCount] source=hidden count=1000003\nProgress Type: 12, Percentage: 26.25\n[M5Lab] Metal fence ms=2000 error=0\n[M5Lab] kd table budget mib=4096 of 18185\n'
        '[M5Lab] mesh memory limit_mib=24576 used_mib=13217 swap_excluded_mib=4659\n'
        '[2026-12-22 16:46:38.263] [error] [728] [MeshService.cpp:RefineMeshPreview:213] Refine mesh Preview failed, error: 8589930566\n')
    result = report(logs)
    assert result['seq'] == 514 and result['last_kernel'] == 'raycast'
    assert result['points'] == 1000003 and result['last_progress_pct'] == 26.25
    assert result['kd_table_mib'] == 4096 and result['mesh_memory_errors'] == 1
    assert (result['mesh_limit_mib'], result['mesh_used_mib'], result['swap_excluded_mib']) == (24576, 13217, 4659)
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
    with (logs/'engine.log').open('a') as log:
        log.write('[M5Lab] kd stack ready bytes=2160\n[M5Lab] kd stack ready bytes=99\n[M5Lab] kd stack dispatch bytes=2160\n')
        for stage, gpu, wall, clear in [('kdfilter',400.,2225.,0),('transfer',20.,2494.,955),('hidden',1.,999.,1)]:
            log.write(f'[M5Lab] slow batch stage={stage} ops=1 gpu_ms={gpu:.1f} wall_ms={wall:.1f} scratch_mib=12 clear_mib={clear} error=0\n')
    result = report(logs)
    assert result['kd_stack_ready'] == [2160] and result['kd_stack_seen'] == [2160]
    assert result['slow_batches']['transfer'] == dict(count=1, gpu_ms=20., wall_ms=2494., max_scratch_mib=12, max_clear_mib=955)
    assert set(result['slow_batches']) == {'kdfilter', 'transfer'}
    assert 'hidden' not in json.dumps(result)
    print('PASS status: empty log, ring wrap, torn row, batch profile and privacy filter')
