#!/usr/bin/env python3
import socket, time
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(('127.0.0.1', 47002))
sock.settimeout(10)
start = time.time()
count = 0
try:
    while time.time() - start < 8:
        data, addr = sock.recvfrom(65536)
        count += 1
        print('got', count, 'len', len(data), 'from', addr)
except Exception as e:
    print('done', count, e)
print('final', count)
