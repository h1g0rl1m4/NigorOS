#!/usr/bin/env python3
"""Capturas de um site com o Chromium sem interface, pelo Chrome DevTools Protocol.

Só biblioteca padrão (cliente WebSocket mínimo). Uso:
  tools/cdp-capturas.py URL PASTA LARGURAxALTURA [secção ...]
Para cada secção: faz scroll até ao elemento com esse id, espera a animação e
grava PASTA/site-<secção>-<L>x<A>.png. Sem secções, grava só a página inicial.
"""
import base64, json, os, socket, struct, subprocess, sys, tempfile, time, urllib.request


class WS:
    def __init__(self, url):
        host, rest = url[len('ws://'):].split('/', 1)
        h, p = host.split(':')
        self.s = socket.create_connection((h, int(p)))
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f'GET /{rest} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                        f'Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
        buf = b''
        while b'\r\n\r\n' not in buf:
            buf += self.s.recv(4096)
        self.extra = buf.split(b'\r\n\r\n', 1)[1]
        self.n = 0

    def _recv(self, k):
        while len(self.extra) < k:
            self.extra += self.s.recv(1 << 20)
        out, self.extra = self.extra[:k], self.extra[k:]
        return out

    def send(self, obj):
        data = json.dumps(obj).encode()
        mask = os.urandom(4)
        hdr = bytes([0x81])
        n = len(data)
        hdr += bytes([0x80 | n]) if n < 126 else (bytes([0x80 | 126]) + struct.pack('>H', n) if n < 65536
                                                   else bytes([0x80 | 127]) + struct.pack('>Q', n))
        self.s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def recv(self):
        msg = b''
        while True:
            b1, b2 = self._recv(2)
            n = b2 & 0x7f
            if n == 126: n = struct.unpack('>H', self._recv(2))[0]
            elif n == 127: n = struct.unpack('>Q', self._recv(8))[0]
            msg += self._recv(n)
            if b1 & 0x80: return json.loads(msg)

    def call(self, method, **params):
        self.n += 1
        self.send({'id': self.n, 'method': method, 'params': params})
        while True:
            m = self.recv()
            if m.get('id') == self.n:
                if 'error' in m: raise RuntimeError(f'{method}: {m["error"]}')
                return m.get('result', {})


def main():
    url, out, size = sys.argv[1], sys.argv[2], sys.argv[3]
    sections = sys.argv[4:]
    w, h = (int(v) for v in size.split('x'))
    os.makedirs(out, exist_ok=True)
    prof = tempfile.mkdtemp()
    port = 9300 + os.getpid() % 500
    chrome = subprocess.Popen(['chromium', '--headless=new', '--no-sandbox', '--disable-gpu', '--hide-scrollbars',
                               f'--remote-debugging-port={port}', f'--user-data-dir={prof}', 'about:blank'],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                pages = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json'))
                break
            except OSError:
                time.sleep(0.2)
        ws = WS(next(p for p in pages if p['type'] == 'page')['webSocketDebuggerUrl'])
        ws.call('Emulation.setDeviceMetricsOverride', width=w, height=h, deviceScaleFactor=1, mobile=False)
        ws.call('Page.enable')
        ws.call('Page.navigate', url=url)
        time.sleep(7)   # intro animada + vídeo inicial
        shots = sections or ['inicio']
        for sec in shots:
            if sec != 'inicio':
                ws.call('Runtime.evaluate', expression=f'''(() => {{
                    const p = document.getElementById({json.dumps(sec)});
                    if (!p) return false;
                    window.scrollTo(0, p.getBoundingClientRect().top + window.scrollY);
                    return true; }})()''')
                time.sleep(3.5)   # transição (≈1 s) + revelação + primeiros frames do vídeo
            png = base64.b64decode(ws.call('Page.captureScreenshot', format='png')['data'])
            path = os.path.join(out, f'site-{sec}-{w}x{h}.png')
            open(path, 'wb').write(png)
            print(len(png), path)
    finally:
        chrome.terminate()


if __name__ == '__main__':
    main()
