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
if __name__=='__main__':unittest.main()
