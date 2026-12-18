"""Opt-in contract model only. The HTTP server still advertises and accepts v1."""
import re
from receiver import Receiver, integer, label, require, validate

LIMITS = dict(activity=6, recent_models=2, spending=3, integrations=4)


def check(packet):
    if 'minor' not in packet:
        return validate(packet)
    integer(packet['minor'])
    require(packet['minor'] == 1)
    extra = set(LIMITS) | {'minor', 'sessions_truncated'}
    validate({k: v for k, v in packet.items() if k not in extra})
    require(type(packet.get('sessions_truncated', False)) is bool)
    sessions = {s['id']: s for s in packet['sessions']}
    sent = packet['sent_at']

    def rows(group, keys, identity, optional=''):
        items = packet.get(group, [])
        require(isinstance(items, list) and len(items) <= LIMITS[group])
        seen = set()
        required = set(keys.split())
        for row in items:
            require(isinstance(row, dict) and required <= set(row) <= required | set(optional.split()))
            key = tuple(row[k] for k in identity.split())
            require(key not in seen)
            seen.add(key)
            for name in row:
                if name.endswith('_at'):
                    integer(row[name])
                    if name not in ('end_at', 'retry_at'):
                        require(row[name] <= sent)
            yield row

    for r in rows('activity', 'id last_activity_at', 'id',
                  'run_id started_at completed_at outcome duration_ms'):
        state = sessions[r['id']]['state']
        if set(r) - {'id', 'last_activity_at'}:
            require(re.fullmatch('[a-z0-9_-]{1,16}', r['run_id']))
        last = r['last_activity_at']
        require(r.get('started_at', 0) <= last)
        require(('outcome' in r) == ('completed_at' in r))
        if 'outcome' in r:
            require(r['completed_at'] == last)
            require(state == {'completed': 'idle', 'aborted': 'idle', 'failed': 'error'}[r['outcome']])
        if 'duration_ms' in r:
            integer(r['duration_ms'])
            require('completed_at' in r)

    for r in rows('recent_models', 'tool model active_at', 'tool model'):
        label(r['model'])
        require(r['tool'] in ('codex', 'opencode'))

    for r in rows('spending', 'account key_alias kind start_at end_at spent_kopecks observed_at',
                  'account key_alias kind'):
        label(r['account'])
        require(re.fullmatch('[a-z0-9_-]{1,16}', r['key_alias']))
        require(r['kind'] in ('day', 'week', 'month'))
        integer(r['spent_kopecks'])
        require(r['start_at'] <= r['observed_at'] < r['end_at'])

    for r in rows('integrations', 'service state checked_at', 'service', 'retry_at'):
        require(r['service'] in ('codex', 'opencode', 'polza_balance', 'polza_spending'))
        require(r['state'] in ('disabled', 'waiting', 'ready', 'unavailable',
                               'auth_required', 'rate_limited'))
        if 'retry_at' in r:
            require(r['state'] == 'rate_limited' and r['retry_at'] > r['checked_at'])


class Preview(Receiver):
    validate = staticmethod(check)

    def view(self):
        view = super().view()
        now = view['now']
        recent, money = {}, {}
        for source in sorted(self.latest):
            packet = self.latest[source][0]
            if view['sources'][source]['online']:
                for row in packet.get('recent_models', []):
                    key = row['tool'], row['model']
                    recent[key] = max(recent.get(key, 0), row['active_at'])
            for row in packet.get('spending', []):
                if view['waiting'] or now is None or not row['start_at'] <= now < row['end_at']:
                    continue
                key = tuple(row[k] for k in ('account','key_alias','kind','start_at','end_at'))
                if key not in money or row['observed_at'] > money[key]['observed_at']:
                    money[key] = dict(row, source=source, stale=now-row['observed_at'] > 300)
        view['recent_models'] = sorted(recent, key=lambda k: (-recent[k], k))[:2]
        view['spending'] = list(money.values())
        return view
