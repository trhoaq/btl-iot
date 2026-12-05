import json
import logging
import os
import threading
from contextlib import asynccontextmanager
from fastapi import FastAPI, Query
import paho.mqtt.client as mqtt
from services.common import db, validate
from services.mqtt_connection import create_client, ConnectionStatus
log = logging.getLogger('telemetry')
mqtt_status = ConnectionStatus()

def ingest(node, frame):
    canonical, digest = validate(frame, node)
    with db() as connection:
        row = connection.execute('SELECT hash FROM measurements WHERE node_id=%s AND batch_id=%s', (node,frame['id'])).fetchone()
        if row:
            if row['hash'] != digest: raise ValueError('duplicate identity with different payload')
            return
        inserted = connection.execute('INSERT INTO measurements(node_id,batch_id,sampled_at,payload,hash) VALUES(%s,%s,%s,%s::jsonb,%s) ON CONFLICT DO NOTHING RETURNING hash',
                           (node,frame['id'],frame.get('sampled_at'),canonical,digest)).fetchone()
        if not inserted:
            existing = connection.execute('SELECT hash FROM measurements WHERE node_id=%s AND batch_id=%s',(node,frame['id'])).fetchone()
            if existing['hash'] != digest: raise ValueError('duplicate identity with different payload')

def worker():
    client, host, port = create_client('telemetry', manual_ack=True)
    def connect(c,u,f,reason,properties):
        mqtt_status.on_connect(reason)
        if not reason.is_failure: c.subscribe('weathernet/v3/nodes/+/telemetry',qos=2)
    def message(c,u,msg):
        try:
            if len(msg.payload)>4096: raise ValueError('oversize payload')
            ingest(msg.topic.split('/')[3],json.loads(msg.payload))
            c.ack(msg.mid,msg.qos)
        except Exception:
            log.exception('ingest failed; reconnecting without acknowledging delivery')
            c.disconnect()
    client.on_connect=connect;client.on_message=message
    client.on_subscribe=mqtt_status.on_subscribe
    client.on_disconnect=mqtt_status.on_disconnect
    while True:
        try:
            client.connect(host,port,30);client.loop_forever(retry_first_connection=True)
        except Exception: log.exception('MQTT reconnect')
        threading.Event().wait(3)

@asynccontextmanager
async def life(app):
    with db() as c: c.execute('CREATE TABLE IF NOT EXISTS measurements(id bigserial PRIMARY KEY,node_id text NOT NULL,batch_id text NOT NULL,sampled_at bigint,payload jsonb NOT NULL,hash text NOT NULL,received_at timestamptz DEFAULT now(),UNIQUE(node_id,batch_id)); CREATE INDEX IF NOT EXISTS measurements_time ON measurements(node_id,sampled_at DESC)')
    threading.Thread(target=worker,daemon=True).start()
    yield
app=FastAPI(lifespan=life)
@app.get('/health')
def health():
    with db() as c: c.execute('SELECT 1')
    return {'ok':True, 'mqtt':mqtt_status.snapshot()}
@app.get('/api/readings')
def readings(node_id:str,after:int|None=None):
    with db() as c:
        rows=c.execute('SELECT id,sampled_at,payload FROM measurements WHERE node_id=%s AND sampled_at >= extract(epoch from now()-interval \'24 hours\')*1000 AND (%s::bigint IS NULL OR id>%s) ORDER BY sampled_at,id LIMIT 5000',(node_id,after,after)).fetchall()
    return {'readings':[{'id':r['id'],'receivedAt':r['sampled_at'],'uart':json.dumps({'data':r['payload']['data']})} for r in rows]}
@app.get('/internal/latest')
def latest():
    with db() as c:
        rows=c.execute('SELECT DISTINCT ON(node_id) node_id,sampled_at FROM measurements WHERE sampled_at IS NOT NULL ORDER BY node_id,sampled_at DESC').fetchall()
    return {r['node_id']:r['sampled_at'] for r in rows}
@app.get('/internal/revision')
def revision():
    with db() as c: return c.execute('SELECT coalesce(max(id),0) AS revision FROM measurements').fetchone()
