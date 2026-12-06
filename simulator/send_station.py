"""Publish a station schema and simulated sensor readings to the weather broker."""
import argparse
import base64
import json
import math
import random
import re
import secrets
import ssl
import sys
import threading
import time
from datetime import datetime, timezone, timedelta
from pathlib import Path
from urllib.parse import urlsplit

import paho.mqtt.client as mqtt


PROJECT = Path(__file__).resolve().parents[1]
TOPIC = "weather/supermini/uart"
METRICS = ("temperature", "humidity", "illuminance", "dust_density", "voltage", "current", "power")


def station_config(path):
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    if not isinstance(data, dict):
        raise ValueError("Station configuration must be an object")
    node = data.get("node_id")
    if not isinstance(node, str) or not re.fullmatch(r"[\w.-]{1,64}", node, re.ASCII):
        raise ValueError("Invalid node_id")
    for key in ("name", "note"):
        if not isinstance(data.get(key, ""), str):
            raise ValueError(f"Invalid {key}")
    if not data.get("name", "").strip():
        raise ValueError("Station name is required")
    for key, maximum in (("latitude", 90), ("longitude", 180)):
        value = data.get(key)
        if type(value) not in (int, float) or not -maximum <= value <= maximum:
            raise ValueError(f"Invalid {key}")
    return {key: data.get(key, "") for key in ("node_id", "name", "latitude", "longitude", "note")}


def broker_config():
    source = (PROJECT / "weather/main/device_config.h").read_text(encoding="utf-8-sig")
    fields = {key: json.loads(value) for key, value in re.findall(
        r'^\s*#define\s+WEATHER_MQTT_(URI|USERNAME|PASSWORD)\s+("(?:\\.|[^"\\])*")', source, re.M)}
    if not all(fields.get(key) for key in ("URI", "USERNAME", "PASSWORD")):
        raise ValueError("Set the MQTT connection in weather/main/device_config.h")
    uri = fields["URI"].strip()
    endpoint = urlsplit(uri if "://" in uri else "mqtts://" + uri)
    if endpoint.scheme != "mqtts" or not endpoint.hostname or endpoint.username or endpoint.password:
        raise ValueError("Invalid MQTT TLS address")
    return endpoint.hostname, endpoint.port or 8883, fields["USERNAME"], fields["PASSWORD"]


def envelope(frame, batch_id):
    line = (json.dumps(frame, ensure_ascii=False, separators=(",", ":")) + "\n").encode()
    if len(line) > 720:
        raise ValueError("Station message exceeds 720 bytes; shorten the station name or note")
    return json.dumps({"id": batch_id, "data": base64.b64encode(line).decode()}, separators=(",", ":"))


def sample(previous):
    hour = datetime.now(timezone(timedelta(hours=7))).hour
    sun = max(0, math.sin((hour - 6) * math.pi / 12))
    targets = (24 + 7 * sun, 80 - 16 * sun, 8 + 4200 * sun, 12, 220, 0.32)
    jitter = (.25, 1, 8 + sun * 100, 1, .8, .015)
    values = {}
    for key, target, noise in zip(METRICS, targets, jitter):
        old = previous.get(key, target)
        value = max(0, old + .12 * (target - old) + random.uniform(-noise, noise))
        values[key] = round(min(value, 100) if key == "humidity" else value, 2)
    values["power"] = round(values["voltage"] * values["current"], 2)
    return values


def run(config):
    host, port, username, password = broker_config()
    boot = secrets.token_hex(8)
    schema = {"version": 1, "type": "schema", **config, "metrics": METRICS}
    # Validate the schema size before opening a connection.
    schema_packet = envelope(schema, boot + "-00000000")
    connected = threading.Event()
    options = {"client_id": "sim_" + boot, "protocol": mqtt.MQTTv311}
    if hasattr(mqtt, "CallbackAPIVersion"):
        options["callback_api_version"] = mqtt.CallbackAPIVersion.VERSION1
    client = mqtt.Client(**options)
    client.username_pw_set(username, password)
    client.tls_set_context(ssl.create_default_context())
    client.reconnect_delay_set(min_delay=1, max_delay=30)

    def on_connect(client, userdata, flags, reason):
        if reason:
            print(f"MQTT connection refused ({reason})", file=sys.stderr, flush=True)
            return
        # Queue schema first on every connection, including broker reconnects.
        client.publish(TOPIC, schema_packet, qos=1)
        connected.set()
        print(f"Connected: {config['node_id']}", flush=True)

    def on_disconnect(client, userdata, reason):
        connected.clear()

    client.on_connect = on_connect
    client.on_disconnect = on_disconnect
    client.connect_async(host, port, keepalive=30)
    client.loop_start()
    start = time.monotonic()
    values = {}
    seq = 0
    try:
        while True:
            if not connected.wait(10):
                print("Waiting for MQTT connection...", flush=True)
                continue
            seq += 1
            values = sample(values)
            frame = {"version": 1, "node_id": config["node_id"], "type": "telemetry",
                     "seq": seq, "uptime_ms": int((time.monotonic() - start) * 1000), "data": values}
            publication = client.publish(TOPIC, envelope(frame, f"{boot}-{seq:08x}"), qos=1)
            if publication.rc == mqtt.MQTT_ERR_SUCCESS:
                print(f"{config['node_id']} #{seq} {values}", flush=True)
            time.sleep(10)
    finally:
        client.disconnect()
        client.loop_stop()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, default=Path(__file__).with_name("station.json"))
    try:
        run(station_config(parser.parse_args().config))
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError) as error:
        sys.exit(str(error))
