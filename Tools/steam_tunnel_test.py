"""Tests PPSSPPSteam.exe (Windows/SteamHelper) on one machine and one Steam account.

Runs one as the host and one as a client in test mode, with echo servers in place of the host's ad hoc
server and relay. Needs a running Steam, and no PPSSPP with a game open. The folder must also have
steam_api64.dll and a steam_appid.txt saying 480.

    python Tools/steam_tunnel_test.py FOLDER_WITH_THE_EXE

With more arguments it measures how steadily 60 datagrams a second get through a bad connection:

    python Tools/steam_tunnel_test.py FOLDER_WITH_THE_EXE LAG_MS LOSS_PERCENT [PROTOCOL]

LAG_MS and LOSS_PERCENT apply in each direction. PROTOCOL 1 is without the datagram handling.
"""
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

OFFSET = 1000  # TEST_PORT_OFFSET
failed = False


class Helper:
    def __init__(self, folder, name, env={}):
        self.name, self.lines = name, []
        self.p = subprocess.Popen([os.path.join(folder, 'PPSSPPSteam.exe')], cwd=folder,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  env={**os.environ, 'PPSSPP_STEAM_TEST': '1', **env}, creationflags=subprocess.CREATE_NO_WINDOW)
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for raw in self.p.stdout:
            self.lines.append(raw.decode('utf-8', 'replace').rstrip())

    def send(self, line):
        self.p.stdin.write((line + '\n').encode())
        self.p.stdin.flush()

    def wait(self, pattern, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            if any(re.search(pattern, l) for l in self.lines):
                return True
            time.sleep(0.02)
        return False


def check(what, ok):
    global failed
    failed = failed or not ok
    print(('ok    ' if ok else 'FAIL  ') + what, flush=True)
    return ok


def connect_helpers(host, client):
    if not check('connected to Steam', host.wait('^ready') and client.wait('^ready')):
        return False
    host.send('host')
    host.wait('^override host')
    client.send('join 1 0')
    ok = client.wait('SteamConnected') and host.wait('SteamPlayerJoined')
    time.sleep(0.5)  # For the protocol version to get across.
    return check('control connection', ok)


def frame(number, size=200):
    data = struct.pack('<Id', number, time.perf_counter()).ljust(size, b'x')
    return struct.pack('<8sHI', b'mac', 1, len(data)) + data


def receive_frames(s, count, out):
    try:
        for _ in range(count):
            size = struct.unpack('<8sHI', receive(s, 14))[2]
            number, sent = struct.unpack('<Id', receive(s, size)[:12])
            now = time.perf_counter()
            out.append((number, now, (now - sent) * 1000))
    except (OSError, struct.error):
        pass


def send_frames(s, count):
    start = time.perf_counter()
    for i in range(count):
        s.sendall(frame(i))
        time.sleep(max(0, start + (i + 1) / 60 - time.perf_counter()))


def measure(host, client):
    """The relay's side of a PDP connection, with datagrams going both ways."""
    count = 60 * 20
    if not connect_helpers(host, client):
        return
    server = socket.socket()
    server.bind(('127.0.0.1', 27313))
    server.listen(1)
    server.settimeout(10)
    a = socket.create_connection(('127.0.0.1', 27313 + OFFSET), 5)
    a.sendall(struct.pack('<i8sH8sH', 0, b'mac', 1, b'', 0))
    b, _ = server.accept()
    for s in (a, b):
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(5)
    check('init packet', len(receive(b, 24)) == 24)
    got = {'to host': [], 'to client': []}
    threads = [threading.Thread(target=receive_frames, args=(b, count, got['to host'])),
               threading.Thread(target=receive_frames, args=(a, count, got['to client'])),
               threading.Thread(target=send_frames, args=(a, count)), threading.Thread(target=send_frames, args=(b, count))]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    for name, frames in got.items():
        check(f'{name}: all {count} arrived once', sorted(f[0] for f in frames) == list(range(count)))
        gaps = sorted((y[1] - x[1]) * 1000 for x, y in zip(frames, frames[1:]))
        delays = sorted(f[2] for f in frames)
        order = sum(y[0] < x[0] for x, y in zip(frames, frames[1:]))
        print(f'      delay: median {delays[len(delays) // 2]:.0f} ms, 99% {delays[len(delays) * 99 // 100]:.0f} ms, worst {delays[-1]:.0f} ms; '
              f'nothing for over 50 ms: {sum(g > 50 for g in gaps)} times, longest {gaps[-1]:.0f} ms; out of order: {order}')
    a.close()
    time.sleep(0.5)
    for h in (host, client):
        print('      ' + h.name + ':', next((l for l in h.lines if 'datagrams received' in l), '-'))


def echo_server(port):
    s = socket.socket()
    s.bind(('127.0.0.1', port))
    s.listen(8)

    def echo(c):
        while True:
            data = c.recv(65536)
            if not data:
                return
            c.sendall(data)

    def serve():
        while True:
            c, _ = s.accept()
            c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=echo, args=(c,), daemon=True).start()
    threading.Thread(target=serve, daemon=True).start()


def receive(s, count):
    got = bytearray()
    while len(got) < count:
        data = s.recv(count - len(got))
        if not data:
            break
        got += data
    return bytes(got)


def run(host, client):
    if not check('connected to Steam', host.wait('^ready') and client.wait('^ready')):
        return
    host.send('game ULES00001 Test Game')
    host.send('host')
    check('lobby', host.wait('^override host'))
    client.send('game ULUS00002 Other Game')
    client.send('join 1 0')  # In test mode the address decides who it connects to.
    check('control connection', client.wait('SteamConnected') and host.wait('SteamPlayerJoined'))
    check('each knows the other\'s game', client.wait('^peer 1 .*ULES00001') and host.wait('^peer 1 .*ULUS00002'))
    check('ping', client.wait(r'^peer 1 \d+ '))
    with socket.create_connection(('127.0.0.1', 27312 + OFFSET), 5):
        check('told that the host has no game open', client.wait('SteamHostNoGame'))
    for port in (27312, 27313):
        echo_server(port)
        with socket.create_connection(('127.0.0.1', port + OFFSET), 5) as s:
            s.settimeout(10)
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            data = os.urandom(1000000)
            if port == 27313:
                # The relay's packet for starting a PTP connection comes first, the rest is up to them.
                data = struct.pack('<i', 2) + data
            threading.Thread(target=s.sendall, args=(data,), daemon=True).start()
            check(f'{port}: 1 MB there and back', receive(s, len(data)) == data)
            times = []
            for _ in range(300):
                start = time.perf_counter()
                s.sendall(b'x' * 100)
                receive(s, 100)
                times.append((time.perf_counter() - start) * 1000)
                time.sleep(0.005)
            times.sort()
            print(f'      100 bytes there and back: median {times[150]:.2f} ms, 95% {times[285]:.2f} ms, worst {times[-1]:.2f} ms')
    host.send('leave')
    check('client leaves with the host', client.wait('SteamHostLeft') and client.wait('^override clear'))


def main():
    folder = os.path.abspath(sys.argv[1])
    env = {}
    if len(sys.argv) > 2:
        env = {'PPSSPP_STEAM_TEST_LAG': sys.argv[2], 'PPSSPP_STEAM_TEST_LOSS': sys.argv[3]}
        if len(sys.argv) > 4:
            env['PPSSPP_STEAM_TEST_PROTOCOL'] = sys.argv[4]
    helpers = [Helper(folder, 'host', env), Helper(folder, 'client', env)]
    try:
        if env:
            measure(*helpers)
        else:
            run(*helpers)
    except OSError as e:
        check(str(e), False)
    finally:
        for h in helpers:
            h.p.stdin.close()
        for h in helpers:
            try:
                check(h.name + ' quits', h.p.wait(6) == 0)
            except subprocess.TimeoutExpired:
                h.p.kill()
                check(h.name + ' quits', False)
        if failed:
            for h in helpers:
                print(f'--- {h.name}')
                print('\n'.join(l for l in h.lines if not re.match('(on|friend) ', l)))
    sys.exit(failed)


main()
