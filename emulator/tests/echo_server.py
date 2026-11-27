#!/usr/bin/env python3
"""Tiny TCP server for modem tests: greets, then echoes each line in upper
case. Serves one client, then exits. Usage: echo_server.py PORT"""
import socket, sys

port = int(sys.argv[1])
srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(('127.0.0.1', port))
srv.listen(1)
srv.settimeout(30)
conn, _ = srv.accept()
conn.sendall(b'WELCOME TO THE ECHO SERVER\r\n')
buf = b''
while True:
    data = conn.recv(256)
    if not data:
        break
    buf += data
    while b'\r' in buf:
        line, buf = buf.split(b'\r', 1)
        line = line.strip(b'\n')
        if line == b'bye':
            conn.sendall(b'GOODBYE\r\n')
            conn.close()
            sys.exit(0)
        conn.sendall(b'YOU SAID: ' + line.upper() + b'\r\n')
conn.close()
