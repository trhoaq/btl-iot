import os
import unittest
from unittest.mock import AsyncMock, patch

import httpx
from fastapi.testclient import TestClient

from services import web


class WebAuth(unittest.TestCase):
    def setUp(self):
        self.env = patch.dict(os.environ, {
            'DASHBOARD_USER': 'manager', 'DASHBOARD_PASSWORD': 'manager-secret',
            'VIEWER_USER': 'reader', 'VIEWER_PASSWORD': 'reader-secret',
            'CONFIG_USER': 'operator', 'CONFIG_PASSWORD': 'operator-secret', 'CONFIG_NODE': 'edge_001',
        })
        self.env.start()
        web.sessions.clear()
        web.failed_logins.clear()
        self.client = TestClient(web.app, base_url='http://testserver')

    def tearDown(self):
        self.client.close()
        self.env.stop()

    def sign_in(self, username, password):
        return self.client.post('/api/login', headers={'Origin': 'http://testserver'},
                                json={'username': username, 'password': password})

    def test_login_and_roles(self):
        self.assertEqual(self.client.get('/api/session').status_code, 401)
        self.assertEqual(self.sign_in('reader', 'wrong').status_code, 401)
        response = self.sign_in('reader', 'reader-secret')
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.json()['role'], 'viewer')
        self.assertIn('httponly', response.headers['set-cookie'].lower())
        self.assertEqual(self.client.get('/api/session').json()['role'], 'viewer')
        self.assertEqual(self.client.put('/api/stations/edge_001/config',
                                         headers={'Origin': 'http://testserver'},
                                         json={'period_ms': 30000}).status_code, 403)
        self.assertEqual(self.client.put('/api/stations/edge_001/metadata',
                                         headers={'Origin': 'http://testserver'}, json={}).status_code, 403)
        self.assertEqual(self.client.post('/api/logout', headers={'Origin': 'http://testserver'}).status_code, 204)
        self.assertEqual(self.client.get('/api/session').status_code, 401)
        self.assertEqual(self.sign_in('manager', 'manager-secret').json()['role'], 'admin')

    def test_manager_can_send_configuration(self):
        self.sign_in('manager', 'manager-secret')
        with patch.object(web.httpx, 'AsyncClient') as client_type:
            client_type.return_value.__aenter__.return_value.put = AsyncMock(
                return_value=httpx.Response(200, json={'status': 'pending'}))
            response = self.client.put('/api/stations/edge_001/config',
                                       headers={'Origin': 'http://testserver'},
                                       json={'period_ms': 30000})
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.json()['status'], 'pending')

    def test_origin_required_for_mutations(self):
        self.assertEqual(self.client.post('/api/login', json={
            'username': 'manager', 'password': 'manager-secret'}).status_code, 403)
        self.sign_in('manager', 'manager-secret')
        self.assertEqual(self.client.put('/api/stations/edge_001/config',
                                         json={'period_ms': 30000}).status_code, 403)

    def test_operator_is_limited_to_one_station_and_no_readings(self):
        self.assertEqual(self.sign_in('operator', 'operator-secret').json()['role'], 'config')
        self.assertEqual(self.client.get('/api/readings?node_id=edge_001').status_code, 403)
        self.assertEqual(self.client.get('/api/stream').status_code, 403)
        self.assertEqual(self.client.put('/api/stations/other/config',
                                         headers={'Origin': 'http://testserver'}, json={'period_ms': 5000}).status_code, 403)
        self.assertEqual(self.client.post('/api/stations/other/firmware',
                                          headers={'Origin': 'http://testserver'}, content=b'firmware').status_code, 403)
        with patch.object(web.httpx, 'AsyncClient') as client_type:
            client_type.return_value.__aenter__.return_value.put = AsyncMock(
                return_value=httpx.Response(200, json={'status': 'pending'}))
            response = self.client.put('/api/stations/edge_001/config',
                                       headers={'Origin': 'http://testserver'}, json={'period_ms': 5000})
        self.assertEqual(response.status_code, 200)


if __name__ == '__main__':
    unittest.main()
