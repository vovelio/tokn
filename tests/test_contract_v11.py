import hmac
import json
from pathlib import Path
import unittest

from contract_v11 import Preview
from receiver import KEYS, Receiver

EXAMPLES = Path(__file__).resolve().parents[1] / 'examples' / 'v1.1'


def sample(source='desktop'):
    return json.loads((EXAMPLES / (source + '.json')).read_bytes())


class Contract(unittest.TestCase):
    def setUp(self):
        self.now = 1800000001
        self.receiver = Preview(lambda: self.now, lambda: self.now)
        self.receiver.boot_id = sample()['boot_id']

    def post(self, p, status=204, size=0):
        body = json.dumps(p).encode().ljust(size)
        sig = hmac.digest(KEYS[p['source']], body, 'sha256').hex()
        self.assertEqual(self.receiver.accept(body, sig), status)

    def test_exact_vectors(self):
        old = Receiver()
        old.boot_id = self.receiver.boot_id
        for source, sig in [
            ('desktop','dc9b7749a1bd27556b32cf22a6de3b0306cc67bbcc400cdfff0eccf224a9ee9c'),
            ('laptop','5264f96b0fc96e93b590d8f37f6787919a7bb4461bc6de99598f30aec96f5a2e')]:
            body = (EXAMPLES / (source+'.json')).read_bytes()
            self.assertEqual(old.accept(body, sig), 400)
            self.assertEqual(self.receiver.accept(body, sig), 204)
            self.assertEqual(self.receiver.accept(body, sig), 409)
        self.assertFalse(old.latest)
        view = self.receiver.view()
        self.assertEqual([x['spent_kopecks'] for x in view['spending']], [121,2101])
        self.assertEqual(view['recent_models'], [('opencode','qwen'),('codex','gpt')])
        self.assertEqual(view['sessions'][1]['state'], 'permission')

    def test_heartbeat_and_expiry(self):
        p = sample()
        self.post(p)
        laptop = sample('laptop')
        laptop['recent_models'][0].update(tool='codex', model='gpt')
        self.post(laptop)
        self.assertEqual(len(self.receiver.view()['recent_models']), 1)
        self.now += 301
        p.update(seq=8, sent_at=self.now)
        p['integrations'][0].update(state='rate_limited', checked_at=self.now, retry_at=self.now+30)
        self.post(p)
        view = self.receiver.view()
        self.assertTrue(view['spending'][0]['stale'])
        self.assertTrue(view['quotas'][0]['stale'])
        self.assertEqual(len(view['sessions']), 1)
        self.now = p['spending'][0]['end_at']
        self.post(dict(p, seq=9, sent_at=self.now))
        self.assertEqual([x['kind'] for x in self.receiver.view()['spending']], ['month'])
        self.now += 30
        self.assertFalse(self.receiver.view()['spending'])

    def test_atomic_validation(self):
        p = sample()
        self.post(p, size=4096)
        p['seq'] += 1
        self.post(p, 413, 4097)
        for group, patch in [('activity',dict(id='unknown')), ('activity',dict(outcome='completed')),
                             ('spending',dict(secret='synthetic')), ('spending',dict(spent_kopecks=True)),
                             ('recent_models',dict(active_at=self.now+1)), ('integrations',dict(state='401'))]:
            bad = dict(sample(), seq=p['seq'])
            bad[group][0].update(patch)
            self.post(bad, 400)
        self.post(dict(p, minor=2), 400)
        self.post(p)

    def test_new_run_and_legacy(self):
        p = sample()
        p['sessions'][0]['state'] = 'idle'
        a = p['activity'][0]
        a.update(completed_at=a['last_activity_at'], outcome='completed', duration_ms=115000)
        self.post(p)
        p = sample()
        p['activity'][0].update(run_id='r2', started_at=self.now-1, last_activity_at=self.now-1)
        self.post(dict(p, seq=8))
        self.assertNotIn('outcome', self.receiver.latest['desktop'][0]['activity'][0])
        self.post(dict(json.loads((EXAMPLES.parent/'desktop.json').read_bytes()), seq=9))
        self.assertFalse(self.receiver.view()['spending'])
