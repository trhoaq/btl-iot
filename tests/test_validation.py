import unittest
import time
from services.common import validate
class Validation(unittest.TestCase):
 def frame(self):return dict(version=1,node_id='nano_001',id='0123456789abcdef-00000001',sampled_at=int(time.time()*1000),data={'temperature':25,'current':None})
 def test_valid(self):self.assertEqual(len(validate(self.frame(),'nano_001')[1]),64)
 def test_null_time(self):
  f=self.frame();f['sampled_at']=None;validate(f,'nano_001')
 def test_identity(self):
  with self.assertRaises(ValueError):validate(self.frame(),'stm32_001')
 def test_nan(self):
  f=self.frame();f['data']['temperature']=float('nan')
  with self.assertRaises(ValueError):validate(f,'nano_001')
 def test_future(self):
  f=self.frame();f['sampled_at']+=120000
  with self.assertRaises(ValueError):validate(f,'nano_001')
 def test_boolean(self):
  f=self.frame();f['data']['temperature']=True
  with self.assertRaises(ValueError):validate(f,'nano_001')
 def test_hash_order(self):
  f=self.frame();g=dict(reversed(list(f.items())));self.assertEqual(validate(f,'nano_001')[1],validate(g,'nano_001')[1])
 def test_old_sample_valid_for_storage(self):
  f=self.frame();f['sampled_at']-=86400001;validate(f,'nano_001')
 def test_esp_diagnostic_schema(self):
  f=self.frame();f.update(node_id='edge_001',source='esp32c3',schema='weathernet.esp.v1',uptime_ms=15000,lost_count=0,config_version=0,data={'wifi_rssi':-61,'free_heap':125000})
  validate(f,'edge_001')
  f['schema']='wrong'
  with self.assertRaises(ValueError):validate(f,'edge_001')
if __name__=='__main__':unittest.main()
