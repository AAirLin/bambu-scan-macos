import json
import sys
import tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from scan_status import report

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
    assert 'hidden' not in json.dumps(result)
    print('PASS status: empty log, ring wrap, torn row and privacy filter')
