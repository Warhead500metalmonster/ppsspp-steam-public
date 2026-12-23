"""Tests PPSSPPSteam.exe (Windows/SteamHelper) on one machine and one Steam account.

Runs one as the host and one as a client in test mode, with echo servers in place of the host's ad hoc
server and relay. Needs a running Steam, and no PPSSPP with a game open. The folder must also have
steam_api64.dll and a steam_appid.txt saying 480.

    python Tools/steam_tunnel_test.py FOLDER_WITH_THE_EXE
"""
import os
import re
import socket
import subprocess
import sys
import threading
import time

OFFSET = 1000  # TEST_PORT_OFFSET
failed = False


class Helper:
    def __init__(self, folder, name):
        self.name, self.lines = name, []
        self.p = subprocess.Popen([os.path.join(folder, 'PPSSPPSteam.exe')], cwd=folder,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  env={**os.environ, 'PPSSPP_STEAM_TEST': '1'}, creationflags=subprocess.CREATE_NO_WINDOW)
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
        data = s.recv(65536)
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
    helpers = [Helper(folder, 'host'), Helper(folder, 'client')]
    try:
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
