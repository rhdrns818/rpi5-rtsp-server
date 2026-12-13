# SETUP -> PLAY 한 번 하고, PLAY 응답과 3초 동안 받은 RTP 패킷 수를 출력
import re
import socket
import sys
import time

H = "100.106.7.42"
U = "rtsp://100.106.7.42:8554/"

rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtp.bind(("0.0.0.0", 50000))
rtp.settimeout(0.2)
s = socket.create_connection((H, 8554))
s.settimeout(8)
cseq = [0]


def req(m, u, e=""):
    cseq[0] += 1
    t0 = time.time()
    s.sendall(f"{m} {u} RTSP/1.0\r\nCSeq: {cseq[0]}\r\n{e}\r\n".encode())
    try:
        r = s.recv(8192).decode(errors="replace")
    except socket.timeout:
        return "(no reply)", time.time() - t0
    return r, time.time() - t0


r, _ = req("SETUP", U + "trackID=0", "Transport: RTP/AVP;unicast;client_port=50000-50001\r\n")
sid = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M).group(1).strip()
r, dt = req("PLAY", U, f"Session: {sid}\r\n")
print(f"PLAY -> {r.splitlines()[0] if r else r}  ({dt:.2f}s)")

n = 0
DUR = float(sys.argv[1]) if len(sys.argv) > 1 else 3
end = time.time() + DUR
while time.time() < end:
    try:
        rtp.recv(2048)
        n += 1
    except socket.timeout:
        pass
print(f"RTP packets in {DUR:.0f}s: {n}")

r, _ = req("TEARDOWN", U, f"Session: {sid}\r\n")
print(f"TEARDOWN -> {r.splitlines()[0] if r else r}")
s.close()
