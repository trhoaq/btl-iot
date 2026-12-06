"""Generate explicitly simulated telemetry through the VPS WSS broker."""
import argparse
import json
import os
import secrets
import ssl
import time
import paho.mqtt.client as mqtt
from send_station import sample
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--host',required=True)
p.add_argument('--node',choices=['nano_001','stm32_001'],default='nano_001')
p.add_argument('--count',type=int,default=10)
p.add_argument('--interval',type=int,default=30)
a=p.parse_args()
client=mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,client_id='sim_'+secrets.token_hex(4),transport='websockets')
client.username_pw_set(a.node,os.environ['WEATHERNET_MQTT_PASSWORD'])
client.tls_set_context(ssl.create_default_context());client.ws_set_options(path='/mqtt')
client.connect(a.host,443,30);client.loop_start();values={};boot=secrets.token_hex(8)
try:
 for seq in range(1,a.count+1):
  values=sample(values)
  frame=dict(version=1,node_id=a.node,id=f'{boot}-{seq:08x}',sampled_at=int(time.time()*1000),data=values)
  publication=client.publish(f'weathernet/v3/nodes/{a.node}/telemetry',json.dumps(frame),qos=2)
  publication.wait_for_publish(timeout=15)
  if not publication.is_published():raise RuntimeError('MQTT QoS2 did not complete')
  print(f'SIMULATED {a.node} #{seq}: {values}',flush=True)
  if seq<a.count:time.sleep(a.interval)
finally:client.disconnect();client.loop_stop()
