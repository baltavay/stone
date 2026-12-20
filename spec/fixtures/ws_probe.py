import base64
import os
import socket
import sys


def recv_exact(sock, n):
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            break
        data += chunk
    return data


host, port = sys.argv[1], int(sys.argv[2])
sock = socket.create_connection((host, port), 5)
key = base64.b64encode(os.urandom(16)).decode()
sock.sendall(
    (
        "GET /ws HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n"
    ).encode()
)
headers = b""
while b"\r\n\r\n" not in headers:
    chunk = sock.recv(4096)
    if not chunk:
        break
    headers += chunk
print(headers.split(b"\r\n", 1)[0].decode())
payload = b"hello"
mask = os.urandom(4)
masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
sock.sendall(bytes([0x81, 0x80 | len(payload)]) + mask + masked)
hdr = recv_exact(sock, 2)
length = hdr[1] & 0x7F
if length == 126:
    length = int.from_bytes(recv_exact(sock, 2), "big")
elif length == 127:
    length = int.from_bytes(recv_exact(sock, 8), "big")
print(recv_exact(sock, length).decode())
sock.close()
