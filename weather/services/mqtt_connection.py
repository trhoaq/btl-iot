"""Shared MQTT transport settings; remote brokers use verified TLS."""
import os
import ssl
import logging
import paho.mqtt.client as mqtt

log = logging.getLogger('uvicorn.error')


def create_client(role, *, manual_ack=False):
    prefix = os.getenv('MQTT_CLIENT_PREFIX', 'weathernet')
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,
                         client_id=f'{prefix}-{role}', clean_session=False,
                         manual_ack=manual_ack)
    client.username_pw_set(os.environ['MQTT_USERNAME'], os.environ['MQTT_PASSWORD'])
    tls = os.getenv('MQTT_TLS', 'false').lower() == 'true'
    host = os.getenv('MQTT_HOST', '127.0.0.1')
    if not tls and host not in ('127.0.0.1', 'localhost', '::1'):
        raise ValueError('Remote MQTT requires MQTT_TLS=true')
    if tls:
        client.tls_set_context(ssl.create_default_context(cafile=os.getenv('MQTT_CA_FILE') or None))
    client.reconnect_delay_set(min_delay=1, max_delay=30)
    return client, host, int(os.getenv('MQTT_PORT', '8883' if tls else '1883'))


class ConnectionStatus:
    def __init__(self):
        self.connected = False
        self.subscribed = False
        self.error = None

    def snapshot(self):
        return {'connected': self.connected, 'subscribed': self.subscribed, 'error': self.error}

    def on_connect(self, reason):
        self.connected = not reason.is_failure
        self.subscribed = False
        self.error = str(reason) if reason.is_failure else None
        log.info('MQTT connection: %s', reason)

    def on_subscribe(self, client, userdata, mid, codes, properties):
        self.subscribed = bool(codes) and not any(code.is_failure for code in codes)
        self.error = None if self.subscribed else 'MQTT subscription rejected'
        log.info('MQTT subscription: %s', ', '.join(map(str, codes)))

    def on_disconnect(self, client, userdata, flags, reason, properties):
        self.connected = self.subscribed = False
        self.error = str(reason)
        log.warning('MQTT disconnected: %s', reason)
