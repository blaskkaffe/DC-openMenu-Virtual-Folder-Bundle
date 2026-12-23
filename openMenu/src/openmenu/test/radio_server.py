#!/usr/bin/env python3
"""A radio station for radio_play_test: radio_server.py <port> <file.mp3> <kbps>. Paths: /live (with titles), /plain, /chunked, /moved,
/list.m3u, /gap (stalls for 6 s after 5 s), /drop (hangs up after 5 s), /aac, /gone, /https."""
import socket, sys, threading, time
port, data, kbps = int(sys.argv[1]), open(sys.argv[2], "rb").read(), int(sys.argv[3])
META = 4000

def serve(c):
    try:
        req = c.recv(4096).decode("latin-1")
        path = req.split()[1]
        base = "http://127.0.0.1:%d" % port
        simple = {"/moved": "HTTP/1.1 302 Found\r\nLocation: %s/list.m3u\r\n\r\n" % base, "/https": "HTTP/1.1 301 Moved\r\nLocation: https://x/\r\n\r\n",
                  "/list.m3u": "HTTP/1.1 200 OK\r\nContent-Type: audio/x-mpegurl\r\n\r\n#EXTM3U\n%s/live\n" % base,
                  "/aac": "HTTP/1.0 200 OK\r\nContent-Type: audio/aacp\r\n\r\n", "/gone": "HTTP/1.0 404 Not Found\r\n\r\n"}
        if path in simple:
            return c.sendall(simple[path].encode())
        meta = path != "/plain" and "Icy-MetaData: 1" in req
        chunked = path == "/chunked"
        c.sendall(("%s 200 OK\r\nicy-name:Test FM\r\nicy-br:%d\r\nContent-Type: audio/mpeg\r\n%s%s\r\n" % ("HTTP/1.1" if chunked else "ICY", kbps,
                  "icy-metaint:%d\r\n" % META if meta else "", "Transfer-Encoding: chunked\r\n" if chunked else "")).encode())
        rate, t0, n = kbps * 125, time.time(), 0
        burst = rate * 4
        for at in range(0, len(data), META):
            b = data[at:at + META]
            if meta and len(b) == META:
                k = at // META
                t = b"StreamTitle='Song %d - The Testers';" % (k // 40) if k % 40 == 0 else b""
                t += b"\0" * (-len(t) % 16)
                b += bytes([len(t) // 16]) + t
            c.sendall(b"%x\r\n%s\r\n" % (len(b), b) if chunked else b)
            n += META
            if path == "/gap" and n - META < burst + rate * 5 <= n:
                time.sleep(9)
                t0 += 5  # and then goes on
            if path == "/drop" and n > burst + rate * 5:
                return
            time.sleep(max(0, (n - burst) / rate - (time.time() - t0)))
        time.sleep(30)
    except OSError:
        pass
    finally:
        c.close()

s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1", port)); s.listen(20)
while True:
    threading.Thread(target=serve, args=(s.accept()[0],), daemon=True).start()
