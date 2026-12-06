"""Native Windows development server and free public web tunnel (no Docker)."""
import argparse
import asyncio
import json
import os
from pathlib import Path
import re
import secrets
import socket
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / 'local-data'
PYTHON = ROOT / 'build/local-runtime/Scripts/python.exe'
PG = ROOT / 'build/tools/pgsql/bin'
CF = ROOT / 'build/tools/cloudflared.exe'
STATE = DATA / 'runtime.json'
STOP = DATA / 'stop'
HIDDEN = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0
sys.path.insert(0, str(ROOT))


def mqtt_settings(role):
    path = DATA / 'mqtt.json'
    if path.exists():
        settings = json.loads(path.read_text(encoding='utf-8'))
        account = settings.get('accounts', {}).get(role, settings)
        return {'MQTT_HOST': settings['host'], 'MQTT_PORT': str(settings.get('port', 8883)),
                'MQTT_TLS': 'true', 'MQTT_CLIENT_PREFIX': settings['client_prefix'],
                'MQTT_USERNAME': account['username'], 'MQTT_PASSWORD': account['password']}
    return {'MQTT_HOST': '127.0.0.1', 'MQTT_PORT': '1883', 'MQTT_TLS': 'false',
            'MQTT_CLIENT_PREFIX': 'weathernet-local',
            'MQTT_USERNAME': role, 'MQTT_PASSWORD': credentials()[role]}


def use_emqx():
    """Import the existing device credentials without printing them."""
    from urllib.parse import urlsplit
    source = (ROOT / 'weather/main/device_config.h').read_text(encoding='utf-8-sig')
    fields = {key: json.loads(value) for key, value in re.findall(
        r'^\s*#define\s+WEATHER_MQTT_(URI|USERNAME|PASSWORD)\s+("(?:\\.|[^"\\])*")', source, re.M)}
    if not all(fields.get(k) for k in ('URI', 'USERNAME', 'PASSWORD')):
        raise ValueError('Complete WEATHER_MQTT_* in weather/main/device_config.h first')
    uri = fields['URI'].strip()
    endpoint = urlsplit(uri if '://' in uri else 'mqtts://' + uri)
    if endpoint.scheme != 'mqtts' or not endpoint.hostname or endpoint.username or endpoint.password:
        raise ValueError('An mqtts:// hostname is required')
    path = DATA / 'mqtt.json'
    if path.exists():
        raise ValueError('local-data/mqtt.json already exists; edit it directly to change broker settings')
    DATA.mkdir(exist_ok=True)
    path.write_text(json.dumps({'provider': 'emqx', 'host': endpoint.hostname,
        'port': endpoint.port or 8883, 'username': fields['USERNAME'], 'password': fields['PASSWORD'],
        'client_prefix': 'weather-' + secrets.token_hex(4)}, indent=2), encoding='utf-8')
    print('EMQX TLS configuration saved to local-data/mqtt.json. Restart services to apply.')


def credentials():
    DATA.mkdir(exist_ok=True)
    path = DATA / 'credentials.json'
    if not path.exists():
        path.write_text(json.dumps({'dashboard_user': 'weather', 'viewer_user': 'viewer', 'config_user': 'config_edge_001', 'config_node': 'edge_001', **{
            key: secrets.token_urlsafe(24) for key in
            ('dashboard_password', 'viewer_password', 'config_password', 'database_password', 'telemetry', 'device', 'demo')
        }}, indent=2), encoding='utf-8')
    result = json.loads(path.read_text(encoding='utf-8'))
    if 'viewer_user' not in result or 'viewer_password' not in result:
        result.setdefault('viewer_user', 'viewer')
        result.setdefault('viewer_password', secrets.token_urlsafe(24))
        path.write_text(json.dumps(result, indent=2), encoding='utf-8')
    if not all(key in result for key in ('config_user', 'config_password', 'config_node')):
        result.setdefault('config_user', 'config_edge_001')
        result.setdefault('config_password', secrets.token_urlsafe(24))
        result.setdefault('config_node', 'edge_001')
        path.write_text(json.dumps(result, indent=2), encoding='utf-8')
    return result


def environment():
    c = credentials()
    return {**os.environ, 'PYTHONUNBUFFERED': '1', 'PYTHONUTF8': '1',
            'DATABASE_URL': f"postgresql://weather:{c['database_password']}@127.0.0.1:54329/weather",
            'MQTT_HOST': '127.0.0.1', 'WEB_TRANSPORT': 'polling',
            'DASHBOARD_USER': c['dashboard_user'], 'DASHBOARD_PASSWORD': c['dashboard_password'],
            'VIEWER_USER': c['viewer_user'], 'VIEWER_PASSWORD': c['viewer_password'],
            'CONFIG_USER': c['config_user'], 'CONFIG_PASSWORD': c['config_password'], 'CONFIG_NODE': c['config_node'],
            'PUBLIC_DIR': str(ROOT / 'web/dist'),
            'TELEMETRY_URL': 'http://127.0.0.1:8001', 'DEVICE_URL': 'http://127.0.0.1:8002'}


def port_open(port):
    with socket.socket() as s:
        s.settimeout(.3)
        return s.connect_ex(('127.0.0.1', port)) == 0


def running():
    import psutil
    try:
        state = json.loads(STATE.read_text())
        p = psutil.Process(state['pid'])
        return abs(p.create_time() - state['created']) < 1 and p.is_running()
    except (OSError, ValueError, KeyError, psutil.Error):
        return False


async def broker():
    from amqtt.broker import Broker
    from passlib.hash import sha512_crypt
    c = credentials()
    password_file = DATA / 'mqtt-passwords'
    password_file.write_text('\n'.join(f'{u}:{sha512_crypt.hash(c[u])}' for u in ('telemetry', 'device', 'demo')))
    b = Broker({'listeners': {'default': {'type': 'tcp', 'bind': '127.0.0.1:1883'}},
                'plugins': {
                    'amqtt.plugins.authentication.FileAuthPlugin': {'password_file': str(password_file)},
                    'amqtt.plugins.topic_checking.TopicAccessControlListPlugin': {
                        'acl': {'telemetry': ['weathernet/v3/nodes/+/telemetry'],
                        'device': ['weathernet/v3/nodes/+/config/reported'],
                                'demo': ['weathernet/v3/nodes/demo_hanoi_001/config/desired']},
                        'publish_acl': {'device': ['weathernet/v3/nodes/+/config/desired',
                                                   'weathernet/v3/nodes/+/ota/request'],
                                        'demo': ['weathernet/v3/nodes/demo_hanoi_001/telemetry',
                                                 'weathernet/v3/nodes/demo_hanoi_001/config/reported']}}
                }})
    await b.start()
    try:
        await asyncio.Event().wait()
    finally:
        await b.shutdown()


def supervise():
    import msvcrt
    import psutil
    import psycopg
    import httpx
    DATA.mkdir(exist_ok=True)
    if not (ROOT / 'web/dist/index.html').is_file():
        raise RuntimeError('React build missing; run npm ci and npm run build in web first')
    lock = (DATA / 'runtime.lock').open('a+b')
    lock.seek(0)
    msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
    STOP.unlink(missing_ok=True)
    state = {'pid': os.getpid(), 'created': psutil.Process().create_time(), 'status': 'starting'}
    def save():
        temp = STATE.with_suffix('.tmp')
        temp.write_text(json.dumps(state, indent=2))
        temp.replace(STATE)
    save()
    children, logs = [], []
    env = environment()
    c = credentials()
    pg_started = False
    remote_mqtt = (DATA / 'mqtt.json').exists()
    state['mqtt_provider'] = 'emqx' if remote_mqtt else 'amqtt-local'
    def spawn(name, args, extra=None):
        log = (DATA / f'{name}.log').open('w', encoding='utf-8')
        logs.append(log)
        child = subprocess.Popen([str(x) for x in args], cwd=ROOT, env={**env, **(extra or {})},
                                 stdout=log, stderr=subprocess.STDOUT, creationflags=HIDDEN)
        children.append((name, child))
        return child
    def check():
        if STOP.exists():
            raise InterruptedError('Stop requested')
        for name, child in children:
            if name == 'tunnel':
                continue
            if child.poll() is not None:
                raise RuntimeError(f'{name} stopped; see local-data/{name}.log')
    try:
        for port in ((54329, 8000, 8001, 8002) if remote_mqtt else (54329, 1883, 8000, 8001, 8002)):
            if port_open(port):
                raise RuntimeError(f'Port {port} already in use; stop its owner before starting.')
        cluster = DATA / 'pgdata'
        if not (cluster / 'PG_VERSION').exists():
            pwfile = DATA / 'pg-password.tmp'
            pwfile.write_text(c['database_password'])
            try:
                subprocess.run([str(PG / 'initdb.exe'), '-D', str(cluster), '-U', 'weather',
                                '--encoding=UTF8', '--locale=C', '--auth=scram-sha-256',
                                '--pwfile', str(pwfile)], check=True, creationflags=HIDDEN)
            finally:
                pwfile.unlink(missing_ok=True)
        spawn('postgres', [PG / 'postgres.exe', '-D', cluster, '-h', '127.0.0.1', '-p', '54329'])
        pg_started = True
        deadline = time.monotonic() + 30
        while True:
            check()
            try:
                with psycopg.connect(env['DATABASE_URL'].rsplit('/', 1)[0] + '/postgres', connect_timeout=2):
                    break
            except psycopg.OperationalError:
                pass
            if time.monotonic() > deadline:
                raise RuntimeError('PostgreSQL startup timeout')
            time.sleep(.25)
        with psycopg.connect(env['DATABASE_URL'].rsplit('/', 1)[0] + '/postgres', autocommit=True) as db:
            if not db.execute("SELECT 1 FROM pg_database WHERE datname='weather'").fetchone():
                db.execute('CREATE DATABASE weather')
        if not remote_mqtt:
            spawn('broker', [PYTHON, __file__, '_broker'])
            deadline = time.monotonic() + 30
            while not port_open(1883):
                check()
                if time.monotonic() > deadline:
                    raise RuntimeError('MQTT broker startup timeout')
                time.sleep(.25)
        for name, port in [('telemetry', 8001), ('device', 8002), ('web', 8000)]:
            extra = mqtt_settings(name) if name != 'web' else {}
            spawn(name, [PYTHON, '-m', 'uvicorn', f'services.{name}:app', '--host', '127.0.0.1',
                         '--port', str(port), '--proxy-headers', '--forwarded-allow-ips', '127.0.0.1'], extra)
        deadline = time.monotonic() + 45
        while True:
            check()
            try:
                with httpx.Client(timeout=2) as probe:
                    signed_in = probe.post('http://127.0.0.1:8000/api/login',
                                           headers={'Origin': 'http://127.0.0.1:8000'},
                                           json={'username': c['dashboard_user'], 'password': c['dashboard_password']})
                    if signed_in.status_code == 200 and probe.get('http://127.0.0.1:8000/api/stations').status_code == 200:
                        break
            except httpx.HTTPError:
                pass
            if time.monotonic() > deadline:
                raise RuntimeError('Services startup timeout; inspect local-data logs')
            time.sleep(.5)
        (DATA / 'quick-tunnel.yml').write_text('{}\n')
        tunnel_args = [CF, '--config', DATA / 'quick-tunnel.yml', 'tunnel', '--no-autoupdate',
                       '--protocol', 'http2', '--url', 'http://127.0.0.1:8000']
        tunnel = spawn('tunnel', tunnel_args)
        retry_at, retry_delay = None, 60
        state.update(status='running', local_url='http://127.0.0.1:8000')
        save()
        while True:
            check()
            if tunnel.poll() is not None:
                if retry_at is None:
                    state.pop('public_url', None)
                    state.update(status='local_only', tunnel_error='Tunnel unavailable; retrying with backoff. See tunnel.log.')
                    retry_at = time.monotonic() + retry_delay
                    state['retry_seconds'] = retry_delay
                    retry_delay = min(retry_delay * 2, 600)
                    save()
                elif time.monotonic() >= retry_at:
                    children.remove(('tunnel', tunnel))
                    tunnel = spawn('tunnel', tunnel_args)
                    retry_at = None
                time.sleep(1)
                continue
            if not state.get('public_url'):
                text = (DATA / 'tunnel.log').read_text(encoding='utf-8', errors='replace')
                match = re.search(r'https://([a-z0-9]+-)+[a-z0-9]+\.trycloudflare\.com', text)
                if match:
                    state['public_url'] = match.group()
                    state['status'] = 'running'
                    state.pop('tunnel_error', None)
                    state.pop('retry_seconds', None)
                    save()
            time.sleep(1)
    except InterruptedError:
        state['status'] = 'stopped'
    except Exception as e:
        state.update(status='error', error=str(e))
        raise
    finally:
        for name, child in reversed(children):
            if name == 'postgres':
                continue
            if child.poll() is None:
                # Windows venv's python.exe launches a second Python process.
                # Stop that process too, otherwise the listening port stays open.
                try:
                    descendants = psutil.Process(child.pid).children(recursive=True)
                except psutil.Error:
                    descendants = []
                for descendant in descendants:
                    try:
                        descendant.terminate()
                    except psutil.Error:
                        pass
                child.terminate()
                try:
                    child.wait(10)
                except subprocess.TimeoutExpired:
                    child.kill()
        if pg_started:
            subprocess.run([str(PG / 'pg_ctl.exe'), '-D', str(DATA / 'pgdata'), '-m', 'fast', '-w', 'stop'],
                           creationflags=HIDDEN)
        for log in logs:
            log.close()
        save()
        lock.close()


def demo(seconds):
    import math
    import threading
    import psycopg
    import paho.mqtt.client as mqtt
    c = credentials()
    node = 'demo_hanoi_001'
    with psycopg.connect(environment()['DATABASE_URL']) as db:
        db.execute('INSERT INTO nodes(node_id,name,latitude,longitude,note) VALUES(%s,%s,%s,%s,%s) '
                   'ON CONFLICT(node_id) DO UPDATE SET name=excluded.name,note=excluded.note',
                   (node, 'Trạm mô phỏng Hoàn Kiếm', 21.0285, 105.8542,
                    'DỮ LIỆU MÔ PHỎNG — dùng kiểm thử web; không phải số đo cảm biến.'))
    ready = threading.Event()
    from services.mqtt_connection import create_client
    os.environ.update(mqtt_settings('demo'))
    client, mqtt_host, mqtt_port = create_client('demo-' + secrets.token_hex(4))
    client.on_connect = lambda cl, u, f, rc, p: ready.set() if not rc.is_failure else None
    client.connect(mqtt_host, mqtt_port)
    client.loop_start()
    try:
        if not ready.wait(10):
            raise RuntimeError('Demo MQTT authentication failed')
        run_id = secrets.token_hex(8)
        seq = 0
        def publish(stamp):
            nonlocal seq
            seq += 1
            wave = math.sin(stamp / 180000)
            frame = {'version': 1, 'node_id': node, 'id': f'{run_id}-{seq:08x}', 'sampled_at': stamp,
                     'data': {'temperature': round(26 + wave, 1), 'humidity': round(68 + 4 * wave, 1),
                              'dustDensity': round(30 + 8 * wave, 1), 'illuminance': round(800 + 100 * wave),
                              'voltage': None, 'current': None, 'power': None}}
            info = client.publish(f'weathernet/v3/nodes/{node}/telemetry', json.dumps(frame), qos=2)
            info.wait_for_publish(timeout=10)
            if not info.is_published():
                raise RuntimeError('MQTT publish timeout')
        now = int(time.time() * 1000)
        for i in range(30, 0, -1):
            publish(now - i * 30000)
        end = time.monotonic() + seconds
        while True:
            publish(int(time.time() * 1000))
            if time.monotonic() + 30 > end:
                break
            time.sleep(30)
        print(f'Published {seq} simulated batches through MQTT QoS 2.')
    finally:
        client.disconnect()
        client.loop_stop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=['start', 'stop', 'status', 'demo', 'use-emqx', '_run', '_broker'])
    parser.add_argument('--seconds', type=int, default=300)
    args = parser.parse_args()
    if args.command == 'use-emqx':
        use_emqx()
    elif args.command == '_run':
        supervise()
    elif args.command == '_broker':
        asyncio.run(broker())
    elif args.command == 'demo':
        demo(args.seconds)
    elif args.command == 'start':
        if running():
            print(STATE.read_text())
            return
        if not (ROOT / 'web/dist/index.html').is_file():
            raise RuntimeError('React build missing; run npm ci and npm run build in web first')
        credentials()
        with (DATA / 'supervisor.log').open('w') as log:
            subprocess.Popen([str(PYTHON), str(Path(__file__).resolve()), '_run'], cwd=ROOT,
                             stdout=log, stderr=subprocess.STDOUT, creationflags=HIDDEN)
        print('Starting. Run status in a few seconds. Password: local-data/credentials.json')
    elif args.command == 'stop':
        if running():
            STOP.touch()
            print('Stop requested; database and services will shut down.')
        else:
            print('Not running.')
    else:
        if STATE.exists():
            state = json.loads(STATE.read_text())
            state['process_running'] = running()
            print(json.dumps(state, indent=2))
        else:
            print('Not started yet.')


if __name__ == '__main__':
    main()
