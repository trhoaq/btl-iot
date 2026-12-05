import asyncio
import json
import os
import secrets
from pathlib import Path
import httpx
from fastapi import FastAPI, Depends, HTTPException, Request
from fastapi.security import HTTPBasic, HTTPBasicCredentials
from fastapi.responses import FileResponse, StreamingResponse, Response
security=HTTPBasic()
def admin(c:HTTPBasicCredentials=Depends(security)):
    password=os.environ.get('DASHBOARD_PASSWORD','')
    if not password or not secrets.compare_digest(c.username.encode(),os.getenv('DASHBOARD_USER','weather').encode()) or not secrets.compare_digest(c.password.encode(),password.encode()):
        raise HTTPException(401,headers={'WWW-Authenticate':'Basic realm="WeatherNet", charset="UTF-8"'})
app=FastAPI(dependencies=[Depends(admin)], docs_url=None, redoc_url=None, openapi_url=None)
TELEMETRY=os.getenv('TELEMETRY_URL','http://127.0.0.1:8001');DEVICE=os.getenv('DEVICE_URL','http://127.0.0.1:8002')
async def get(url,params=None):
    async with httpx.AsyncClient(timeout=5) as c:
        r=await c.get(url,params=params);r.raise_for_status();return r.json()
@app.get('/api/runtime')
async def runtime():
    return {'transport': os.getenv('WEB_TRANSPORT', 'sse'), 'pollIntervalMs': 10000}
@app.get('/api/stations')
async def stations():
    s,latest=await asyncio.gather(get(DEVICE+'/api/stations'),get(TELEMETRY+'/internal/latest'))
    for row in s['stations']:row['lastReceivedAt']=latest.get(row['node_id'])
    return s
@app.get('/api/readings')
async def readings(request:Request):return await get(TELEMETRY+'/api/readings',request.query_params)
@app.put('/api/stations/{node}/{action}')
async def update(node:str,action:str,request:Request):
    if action not in ('config','metadata'):raise HTTPException(404)
    origin=request.headers.get('origin')
    if origin and origin.rstrip('/')!=str(request.base_url).rstrip('/'):raise HTTPException(403)
    async with httpx.AsyncClient(timeout=5) as c:
        r=await c.put(f'{DEVICE}/api/stations/{node}/{action}',json=await request.json())
    return Response(r.content,status_code=r.status_code,media_type='application/json')
@app.get('/api/stream')
async def stream(request:Request):
    async def events():
        last=None
        while not await request.is_disconnected():
            try:
                revision, devices = await asyncio.gather(get(TELEMETRY+'/internal/revision'), get(DEVICE+'/api/stations'))
                revision = json.dumps([revision, devices],sort_keys=True)
                if revision!=last:
                    yield 'event: update\ndata: '+json.dumps({'revision':revision})+'\n\n';last=revision
                else:yield ': heartbeat\n\n'
            except httpx.HTTPError:yield 'event: unavailable\ndata: {}\n\n'
            await asyncio.sleep(1)
    return StreamingResponse(events(),media_type='text/event-stream',headers={'Cache-Control':'no-cache','X-Accel-Buffering':'no'})
@app.get('/{asset:path}')
def assets(asset:str):
    root=Path(os.getenv('PUBLIC_DIR','web/public')).resolve();target=(root/(asset or 'index.html')).resolve()
    if not target.is_relative_to(root) or not target.is_file():raise HTTPException(404)
    return FileResponse(target,headers={'Cache-Control':'no-store'})
