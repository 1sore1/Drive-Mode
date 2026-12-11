#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Loopback-only UI harness backed by the compiled ARM C++ simulator."""
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import argparse
import json
try:
    from .arm_simulator import Simulator, ROOT
except ImportError:
    from arm_simulator import Simulator, ROOT


def serve(port):
    simulator = Simulator()
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args): pass
        def reply(self, body, content_type='application/json', status=200):
            if not isinstance(body, bytes): body = json.dumps(body).encode()
            self.send_response(status)
            self.send_header('Content-Type', content_type)
            self.send_header('Cache-Control', 'no-store')
            self.send_header('X-Content-Type-Options', 'nosniff')
            self.end_headers(); self.wfile.write(body)
        def do_GET(self):
            if self.path == '/': self.reply((ROOT / 'preview/index.html').read_bytes(), 'text/html; charset=utf-8')
            elif self.path == '/state': self.reply(simulator.state())
            else: self.reply({'error': 'Not found'}, status=404)
        def do_POST(self):
            # Only same-origin requests; nothing reaches a vehicle or external host.
            if self.headers.get('Origin') not in (None, f'http://127.0.0.1:{port}'):
                return self.reply({'error': 'Wrong origin'}, status=403)
            try:
                length = int(self.headers.get('Content-Length', '0'))
                if not 0 < length <= 1024: raise ValueError('Invalid request length')
                data = json.loads(self.rfile.read(length))
                if self.path == '/choose': state = simulator.choose(data['index'])
                elif self.path == '/reset': state = simulator.reset(data['edition'], data.get('demo', True))
                elif self.path == '/dismiss': state = simulator.dismiss()
                else: return self.reply({'error': 'Not found'}, status=404)
                self.reply(state)
            except (ValueError, KeyError, TypeError) as error:
                self.reply({'error': str(error)}, status=400)
    print(f'ARM C++ simulator: http://127.0.0.1:{port}', flush=True)
    HTTPServer(('127.0.0.1', port), Handler).serve_forever()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', type=int, default=8765)
    serve(parser.parse_args().port)
