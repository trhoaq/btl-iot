import json
import os
import threading
import re
from urllib.parse import urlsplit
from contextlib import asynccontextmanager
from fastapi import FastAPI, HTTPException
from pydantic import BaseModel, Field
import paho.mqtt.client as mqtt
from services.common import db
from services.mqtt_connection import create_client, ConnectionStatus
client, mqtt_host, mqtt_port = create_client('device')
mqtt_status = ConnectionStatus()
class Config(BaseModel):
    period_ms:int|None=Field(default=None,ge=1000,le=300000)
    ntp_server:str|None=Field(default=None,min_length=1,max_length=120)
    wifi_ssid:str|None=Field(default=None,min_length=1,max_length=32)
    wifi_password:str|None=Field(default=None,max_length=63)
class Metadata(BaseModel):
    name:str=Field(min_length=1,max_length=120)
    latitude:float=Field(ge=-90,le=90)
    longitude:float=Field(ge=-180,le=180)
    note:str=Field(default='',max_length=500)
class OtaJob(BaseModel):
    url:str
    sha256:str=Field(pattern=r'^[0-9a-f]{64}$')
    token:str=Field(min_length=32,max_length=128)
def publish(node,config):
    return client.publish(f'weathernet/v3/nodes/{node}/config/desired',json.dumps(config),qos=2,retain=True)
def connected(c,u,f,reason,properties):
    mqtt_status.on_connect(reason)
    if reason.is_failure:return
    c.subscribe('weathernet/v3/nodes/+/config/reported',qos=2)
    with db() as d:
        for row in d.execute('SELECT node_id,desired FROM nodes WHERE version>0 AND desired IS NOT NULL'):
            publish(row['node_id'],row['desired'])
def reported(c,u,msg):
    try:
        if len(msg.payload)>1024:return
        body=json.loads(msg.payload);node=msg.topic.split('/')[3]
        if not isinstance(body,dict) or type(body.get('version')) is not int:return
        body={key:body[key] for key in ('version','status','period_ms','wifi_connected','ota_status') if key in body}
        with db() as d:d.execute("UPDATE nodes SET reported=coalesce(reported,'{}'::jsonb) || %s::jsonb WHERE node_id=%s AND version=%s",(json.dumps(body),node,body.get('version')))
    except (ValueError,KeyError):pass
@asynccontextmanager
async def life(app):
    with db() as c:
        c.execute("CREATE TABLE IF NOT EXISTS nodes(node_id text PRIMARY KEY,name text,latitude float8,longitude float8,note text DEFAULT '',version integer DEFAULT 0,period_ms integer DEFAULT 30000,reported jsonb)")
        c.execute('ALTER TABLE nodes ADD COLUMN IF NOT EXISTS desired jsonb')
        c.execute('ALTER TABLE nodes ADD COLUMN IF NOT EXISTS archived boolean NOT NULL DEFAULT false')
        c.execute("UPDATE nodes SET archived=true WHERE node_id IN ('nano_001','stm32_001') AND archived=false")
        config_node = os.getenv('CONFIG_NODE', 'edge_001')
        c.execute('INSERT INTO nodes(node_id,name,period_ms) VALUES(%s,%s,5000) ON CONFLICT DO NOTHING',
                  (config_node, f'ESP {config_node}'))
        c.execute('UPDATE nodes SET period_ms=5000 WHERE node_id=%s AND version=0 AND desired IS NULL',
                  (config_node,))
    client.on_connect=connected;client.on_message=reported
    client.on_subscribe=mqtt_status.on_subscribe;client.on_disconnect=mqtt_status.on_disconnect
    client.connect_async(mqtt_host,mqtt_port,30);client.loop_start()
    yield
    client.disconnect();client.loop_stop()
app=FastAPI(lifespan=life)
@app.get('/health')
def health():
    return {'mqtt':mqtt_status.snapshot()}
@app.get('/api/stations')
def stations():
    with db() as c:return {'stations':c.execute('SELECT node_id,name,latitude,longitude,note,version,period_ms,reported FROM nodes WHERE NOT archived ORDER BY node_id').fetchall()}
@app.put('/api/stations/{node}/metadata')
def metadata(node:str,body:Metadata):
    with db() as c:
        row=c.execute('UPDATE nodes SET name=%s,latitude=%s,longitude=%s,note=%s WHERE node_id=%s RETURNING node_id',(body.name,body.latitude,body.longitude,body.note,node)).fetchone()
        if not row:raise HTTPException(404)
    return {'ok':True}
@app.put('/api/stations/{node}/config')
def config(node:str,body:Config):
    changes=body.model_dump(exclude_unset=True,exclude_none=True)
    if not changes:raise HTTPException(422,'empty_config')
    if ('wifi_password' in changes) != ('wifi_ssid' in changes):raise HTTPException(422,'wifi_pair_required')
    if 'wifi_ssid' in changes and (len(changes['wifi_ssid'].encode('utf-8'))>32 or len(changes['wifi_password'].encode('utf-8'))>63 or
                                   any(ord(ch)<32 for ch in changes['wifi_ssid']+changes['wifi_password'])):
        raise HTTPException(422,'wifi_length')
    if 'ntp_server' in changes and not re.fullmatch(r'[A-Za-z0-9.-]{1,120}',changes['ntp_server']):
        raise HTTPException(422,'invalid_ntp_server')
    with db() as c:
        previous=c.execute('SELECT version,period_ms,desired FROM nodes WHERE node_id=%s FOR UPDATE',(node,)).fetchone()
        if not previous:raise HTTPException(404)
        desired={**(previous['desired'] or {}),**changes,'version':previous['version']+1}
        desired.setdefault('period_ms',previous['period_ms'])
        row=c.execute('UPDATE nodes SET version=%s,period_ms=%s,desired=%s::jsonb,reported=NULL WHERE node_id=%s RETURNING version,period_ms',
                      (desired['version'],desired['period_ms'],json.dumps(desired),node)).fetchone()
    publish(node,desired)
    return {**row,'status':'pending'}

@app.post('/api/stations/{node}/ota')
def ota(node:str,body:OtaJob):
    if urlsplit(body.url).scheme!='https':raise HTTPException(422,'https_required')
    if not mqtt_status.connected:raise HTTPException(503,'mqtt_offline')
    with db() as c:
        if not c.execute('SELECT 1 FROM nodes WHERE node_id=%s',(node,)).fetchone():raise HTTPException(404)
    message={'url':body.url,'sha256':body.sha256,'token':body.token}
    info=client.publish(f'weathernet/v3/nodes/{node}/ota/request',json.dumps(message),qos=2,retain=False)
    if info.rc != mqtt.MQTT_ERR_SUCCESS:raise HTTPException(503,'mqtt_publish_failed')
    return {'status':'sent'}
