import asyncio
import hashlib
import json
import os
import secrets
import time
from pathlib import Path
from uuid import uuid4

import httpx
from fastapi import Depends, FastAPI, HTTPException, Request
from fastapi.responses import FileResponse, Response, StreamingResponse
from services.common import db
from pydantic import BaseModel, Field

app = FastAPI(docs_url=None, redoc_url=None, openapi_url=None)
TELEMETRY = os.getenv('TELEMETRY_URL', 'http://127.0.0.1:8001')
DEVICE = os.getenv('DEVICE_URL', 'http://127.0.0.1:8002')
SESSION_SECONDS = 12 * 60 * 60
sessions = {}
failed_logins = {}


class Login(BaseModel):
    username: str = Field(min_length=1, max_length=120)
    password: str = Field(min_length=1, max_length=256)


def public_dir():
    return Path(os.getenv('PUBLIC_DIR', 'web/dist')).resolve()


def session(request: Request):
    token = request.cookies.get('wn_session')
    entry = sessions.get(token) if token else None
    if not entry:
        return None
    if entry['expires'] <= time.time():
        sessions.pop(token, None)
        return None
    return entry


def require_user(request: Request):
    user = session(request)
    if not user:
        raise HTTPException(401, 'login_required')
    return user


def require_admin(user=Depends(require_user)):
    if user['role'] != 'admin':
        raise HTTPException(403, 'admin_required')
    return user


def require_dashboard(user=Depends(require_user)):
    if user['role'] == 'config':
        raise HTTPException(403, 'dashboard_required')
    return user


def can_configure(user, node):
    if user['role'] == 'admin':
        return True
    return user['role'] == 'config' and node == os.getenv('CONFIG_NODE', 'edge_001')


FIRMWARE_MAX = 0x1E0000


def firmware_store():
    path = Path('local-data/firmware').resolve()
    path.mkdir(parents=True, exist_ok=True)
    return path


def ensure_firmware_table(database):
    database.execute('CREATE TABLE IF NOT EXISTS firmware_jobs(id text PRIMARY KEY,node_id text NOT NULL,token_hash text NOT NULL,sha256 text NOT NULL,expires_at timestamptz NOT NULL)')


def same_origin(request: Request):
    origin = request.headers.get('origin')
    if not origin or origin.rstrip('/') != str(request.base_url).rstrip('/'):
        raise HTTPException(403, 'invalid_origin')


def role_for(username: str, password: str):
    for role, user_key, password_key in (
        ('admin', 'DASHBOARD_USER', 'DASHBOARD_PASSWORD'),
        ('viewer', 'VIEWER_USER', 'VIEWER_PASSWORD'),
        ('config', 'CONFIG_USER', 'CONFIG_PASSWORD'),
    ):
        expected_user = os.getenv(user_key, '')
        expected_password = os.getenv(password_key, '')
        if expected_user and expected_password and secrets.compare_digest(username.encode(), expected_user.encode()) and secrets.compare_digest(password.encode(), expected_password.encode()):
            return role
    return None


@app.post('/api/login')
def login(body: Login, request: Request):
    same_origin(request)
    source = request.client.host if request.client else 'unknown'
    now = time.time()
    attempts = [stamp for stamp in failed_logins.get(source, []) if now - stamp < 300]
    if len(attempts) >= 8:
        raise HTTPException(429, 'too_many_attempts')
    role = role_for(body.username, body.password)
    if not role:
        failed_logins[source] = attempts + [now]
        raise HTTPException(401, 'invalid_credentials')
    failed_logins.pop(source, None)
    for token, entry in list(sessions.items()):
        if entry['expires'] <= now:
            sessions.pop(token, None)
    token = secrets.token_urlsafe(32)
    sessions[token] = {'username': body.username, 'role': role, 'expires': now + SESSION_SECONDS}
    response = Response(json.dumps({'username': body.username, 'role': role}), media_type='application/json')
    response.set_cookie('wn_session', token, max_age=SESSION_SECONDS, httponly=True,
                        secure=request.url.scheme == 'https', samesite='lax', path='/')
    response.headers['Cache-Control'] = 'no-store'
    return response


@app.post('/api/logout')
def logout(request: Request):
    same_origin(request)
    sessions.pop(request.cookies.get('wn_session'), None)
    response = Response(status_code=204)
    response.delete_cookie('wn_session', path='/')
    response.headers['Cache-Control'] = 'no-store'
    return response


@app.get('/api/session')
def get_session(user=Depends(require_user)):
    return {'username': user['username'], 'role': user['role']}


async def get(url, params=None):
    async with httpx.AsyncClient(timeout=5) as client:
        response = await client.get(url, params=params)
        response.raise_for_status()
        return response.json()


@app.get('/api/runtime')
async def runtime(user=Depends(require_user)):
    return {'transport': os.getenv('WEB_TRANSPORT', 'sse'), 'pollIntervalMs': 10000}


@app.get('/api/stations')
async def stations(user=Depends(require_user)):
    rows, latest = await asyncio.gather(get(DEVICE + '/api/stations'), get(TELEMETRY + '/internal/latest'))
    if user['role'] == 'config':
        rows['stations'] = [row for row in rows['stations'] if row['node_id'] == os.getenv('CONFIG_NODE', 'edge_001')]
    for row in rows['stations']:
        row['lastReceivedAt'] = latest.get(row['node_id'])
    return rows


@app.get('/api/readings')
async def readings(request: Request, user=Depends(require_dashboard)):
    return await get(TELEMETRY + '/api/readings', request.query_params)


@app.put('/api/stations/{node}/{action}')
async def update(node: str, action: str, request: Request, user=Depends(require_user)):
    if action not in ('config', 'metadata'):
        raise HTTPException(404)
    if not can_configure(user, node):
        raise HTTPException(403, 'station_forbidden')
    same_origin(request)
    async with httpx.AsyncClient(timeout=5) as client:
        response = await client.put(f'{DEVICE}/api/stations/{node}/{action}', json=await request.json())
    return Response(response.content, status_code=response.status_code, media_type='application/json')


@app.post('/api/stations/{node}/firmware')
async def upload_firmware(node: str, request: Request, user=Depends(require_user)):
    if not can_configure(user, node):
        raise HTTPException(403, 'station_forbidden')
    same_origin(request)
    if request.url.scheme != 'https':
        raise HTTPException(400, 'https_required_for_ota')
    size_header = request.headers.get('content-length', '0')
    if not size_header.isdigit() or int(size_header) > FIRMWARE_MAX:
        raise HTTPException(413, 'firmware_too_large')
    body = bytearray()
    async for chunk in request.stream():
        body.extend(chunk)
        if len(body) > FIRMWARE_MAX:
            raise HTTPException(413, 'firmware_too_large')
    if not 1024 <= len(body) <= FIRMWARE_MAX or body[0] != 0xE9:
        raise HTTPException(422, 'invalid_esp_image')
    name = uuid4().hex
    token = secrets.token_urlsafe(32)
    digest = hashlib.sha256(body).hexdigest()
    (firmware_store() / name).write_bytes(body)
    with db() as database:
        ensure_firmware_table(database)
        database.execute("INSERT INTO firmware_jobs VALUES(%s,%s,%s,%s,now()+interval '1 hour')",
                         (name,node,hashlib.sha256(token.encode()).hexdigest(),digest))
    url = str(request.base_url) + 'api/device/firmware/' + name
    async with httpx.AsyncClient(timeout=5) as client:
        result = await client.post(f'{DEVICE}/api/stations/{node}/ota', json={'url':url,'sha256':digest,'token':token})
    if not result.is_success:
        raise HTTPException(502, 'ota_publish_failed')
    return {'status':'sent','sha256':digest}


@app.get('/api/device/firmware/{job_id}')
def download_firmware(job_id: str, request: Request):
    if len(job_id) != 32 or any(ch not in '0123456789abcdef' for ch in job_id):
        raise HTTPException(404)
    token = request.headers.get('Authorization', '').removeprefix('Bearer ')
    with db() as database:
        ensure_firmware_table(database)
        row = database.execute('SELECT token_hash FROM firmware_jobs WHERE id=%s AND expires_at>now()', (job_id,)).fetchone()
    if not row or not secrets.compare_digest(hashlib.sha256(token.encode()).hexdigest(), row['token_hash']):
        raise HTTPException(403)
    target = firmware_store() / job_id
    if not target.is_file():
        raise HTTPException(404)
    return FileResponse(target, media_type='application/octet-stream', headers={'Cache-Control':'no-store'})


@app.get('/api/stream')
async def stream(request: Request, user=Depends(require_dashboard)):
    async def events():
        last = None
        while not await request.is_disconnected():
            if not session(request):
                break
            try:
                revision, devices = await asyncio.gather(get(TELEMETRY + '/internal/revision'), get(DEVICE + '/api/stations'))
                revision = json.dumps([revision, devices], sort_keys=True)
                if revision != last:
                    yield 'event: update\ndata: ' + json.dumps({'revision': revision}) + '\n\n'
                    last = revision
                else:
                    yield ': heartbeat\n\n'
            except httpx.HTTPError:
                yield 'event: unavailable\ndata: {}\n\n'
            await asyncio.sleep(1)
    return StreamingResponse(events(), media_type='text/event-stream', headers={'Cache-Control': 'no-cache', 'X-Accel-Buffering': 'no'})


@app.get('/{asset:path}')
def assets(asset: str):
    root = public_dir()
    target = (root / (asset or 'index.html')).resolve()
    if asset.startswith('api/') or not target.is_relative_to(root) or not target.is_file():
        raise HTTPException(404)
    return FileResponse(target, headers={'Cache-Control': 'no-store' if target.name == 'index.html' else 'public, max-age=3600'})
