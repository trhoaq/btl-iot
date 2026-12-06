import os
import json
import math
import hashlib
import re
from datetime import datetime, timezone

def db():
    import psycopg
    from psycopg.rows import dict_row
    return psycopg.connect(os.environ['DATABASE_URL'], row_factory=dict_row)

def validate(frame, node):
    if not re.fullmatch(r'[A-Za-z0-9_.-]{1,23}', node) or frame.get('node_id') != node:
        raise ValueError('node/topic mismatch')
    if frame.get('version') != 1 or not re.fullmatch(r'[0-9a-f]{16}-[0-9a-f]{8}', frame.get('id', '')):
        raise ValueError('invalid identity')
    if frame.get('source') == 'esp32c3':
        if frame.get('schema') != 'weathernet.esp.v1' or any(type(frame.get(key)) is not int or frame[key] < 0 for key in ('uptime_ms','lost_count','config_version')):
            raise ValueError('invalid ESP schema')
    data = frame.get('data')
    if not isinstance(data, dict) or not 1 <= len(data) <= 24:
        raise ValueError('invalid data')
    for key, value in data.items():
        if not isinstance(key, str) or len(key) > 80 or (value is not None and (type(value) not in (float,int) or not math.isfinite(value))):
            raise ValueError('invalid metric')
    sampled = frame.get('sampled_at')
    if sampled is not None and (type(sampled) not in (float,int) or not math.isfinite(sampled) or sampled < 0 or sampled > datetime.now(timezone.utc).timestamp()*1000 + 60000):
        raise ValueError('invalid timestamp')
    canonical = json.dumps(frame, sort_keys=True, separators=(',', ':'), allow_nan=False)
    return canonical, hashlib.sha256(canonical.encode()).hexdigest()
