import json
import os
import threading
from contextlib import asynccontextmanager
from fastapi import FastAPI, HTTPException
from pydantic import BaseModel, Field
import paho.mqtt.client as mqtt
from services.common import db
from services.mqtt_connection import create_client, ConnectionStatus
client, mqtt_host, mqtt_port = create_client('device')
mqtt_status = ConnectionStatus()
class Config(BaseModel):
    period_ms:int=Field(ge=30000,le=300000)
class Metadata(BaseModel):
    name:str=Field(min_length=1,max_length=120)
    latitude:float=Field(ge=-90,le=90)
    longitude:float=Field(ge=-180,le=180)
    note:str=Field(default='',max_length=500)
def publish(node,config):
    return client.publish(f'weathernet/v3/nodes/{node}/config/desired',json.dumps(config),qos=2,retain=True)
def connected(c,u,f,reason,properties):
    mqtt_status.on_connect(reason)
    if reason.is_failure:return
    c.subscribe('weathernet/v3/nodes/+/config/reported',qos=2)
    with db() as d:
        for row in d.execute('SELECT node_id,version,period_ms FROM nodes WHERE version>0'):
            publish(row['node_id'],{'version':row['version'],'period_ms':row['period_ms']})
def reported(c,u,msg):
    try:
        if len(msg.payload)>1024:return
        body=json.loads(msg.payload);node=msg.topic.split('/')[3]
        with db() as d:d.execute('UPDATE nodes SET reported=%s::jsonb WHERE node_id=%s AND version=%s',(json.dumps(body),node,body.get('version')))
    except (ValueError,KeyError):pass
@asynccontextmanager
async def life(app):
    with db() as c:
        c.execute("CREATE TABLE IF NOT EXISTS nodes(node_id text PRIMARY KEY,name text,latitude float8,longitude float8,note text DEFAULT '',version integer DEFAULT 0,period_ms integer DEFAULT 30000,reported jsonb)")
        for node,name in [('nano_001','Trạm Nano'),('stm32_001','Trạm STM32')]:c.execute('INSERT INTO nodes(node_id,name) VALUES(%s,%s) ON CONFLICT DO NOTHING',(node,name))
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
    with db() as c:return {'stations':c.execute('SELECT * FROM nodes ORDER BY node_id').fetchall()}
@app.put('/api/stations/{node}/metadata')
def metadata(node:str,body:Metadata):
    with db() as c:
        row=c.execute('UPDATE nodes SET name=%s,latitude=%s,longitude=%s,note=%s WHERE node_id=%s RETURNING node_id',(body.name,body.latitude,body.longitude,body.note,node)).fetchone()
        if not row:raise HTTPException(404)
    return {'ok':True}
@app.put('/api/stations/{node}/config')
def config(node:str,body:Config):
    with db() as c:
        row=c.execute('UPDATE nodes SET version=version+1,period_ms=%s WHERE node_id=%s RETURNING version,period_ms',(body.period_ms,node)).fetchone()
        if not row:raise HTTPException(404)
    publish(node,row)
    return {**row,'status':'pending'}
