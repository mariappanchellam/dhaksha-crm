#!/usr/bin/env python3
"""The browser version must arrive whole over a slow line, and must not be sent again when unchanged.

  python3 app/tests/slow_download_test.py http://127.0.0.1:8090 build/web [kilobytes per second, default 150]

Fetches dhaksha_crm.wasm as a browser would (gzip), reading no faster than the given speed, and compares
it with the file in the web folder. Then asks again with the ETag and expects "304 Not Modified".
(A server that closes a connection as idle while it is still sending fails the first check.)
"""
import hashlib, http.client, sys, time, urllib.parse

url, web, speed = sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 150
u = urllib.parse.urlparse(url)
expected = open(web + "/dhaksha_crm.wasm.gz", "rb").read()
conn = http.client.HTTPConnection(u.hostname, u.port, timeout=120)
conn.request("GET", "/dhaksha_crm.wasm", headers={"Accept-Encoding": "gzip"})
r = conn.getresponse()
got, started = b"", time.time()
try:
    while True:
        chunk = r.read(speed * 1024 // 4)
        if not chunk:
            break
        got += chunk
        time.sleep(0.25)
except (http.client.IncompleteRead, ConnectionError) as e:
    got += getattr(e, "partial", b"")
took = time.time() - started
if hashlib.sha256(got).digest() != hashlib.sha256(expected).digest():
    sys.exit(f"FAILED: got {len(got)} of {len(expected)} bytes in {took:.0f} s: the download was cut off")
print(f"  ok: all {len(got)} bytes arrived in {took:.0f} s at about {speed} KB per second")
etag = r.getheader("ETag")
conn = http.client.HTTPConnection(u.hostname, u.port, timeout=30)
conn.request("GET", "/dhaksha_crm.wasm", headers={"Accept-Encoding": "gzip", "If-None-Match": etag or ""})
r2 = conn.getresponse(); body = r2.read()
if not etag or r2.status != 304 or body:
    sys.exit(f"FAILED: an unchanged file was sent again (status {r2.status}, ETag {etag})")
print("  ok: an unchanged file is answered with 304 and not sent again")
print("OK: slow download test passed")
