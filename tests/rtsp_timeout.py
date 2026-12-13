# 세션 타임아웃 테스트: SETUP -> PLAY 후 클라이언트가 어떻게 행동하느냐에 따라 서버가 세션을 언제 끝내는지 본다
#   python3 rtsp_timeout.py <mode> <초>
#   silent    : 아무것도 보내지 않는다 (FIN 없이 사라진 클라이언트와 서버 입장에서 같음)
#   rtcp      : RTSP는 보내지 않고 5초마다 RTCP RR만 보낸다
#   keepalive : 30초마다 GET_PARAMETER를 보낸다
import re
import select
import socket
import struct
import sys
import time

MODE = sys.argv[1]
DUR = int(sys.argv[2])
H = "127.0.0.1"
U = f"rtsp://{H}:8554/"
RTP_PORT = 50020

rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtp.bind(("0.0.0.0", RTP_PORT))
rtcp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtcp.bind(("0.0.0.0", RTP_PORT + 1))
s = socket.create_connection((H, 8554))
s.settimeout(5)
cseq = [0]


def req(m, u, e=""):
    cseq[0] += 1
    s.sendall(f"{m} {u} RTSP/1.0\r\nCSeq: {cseq[0]}\r\n{e}\r\n".encode())
    return s.recv(8192).decode(errors="replace")


r = req("SETUP", U + "trackID=0", f"Transport: RTP/AVP;unicast;client_port={RTP_PORT}-{RTP_PORT + 1}\r\n")
sid = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M).group(1).strip()
print("SETUP Session header:", re.search(r"^Session:.*$", r, re.M).group(0).strip())
print("PLAY ->", req("PLAY", U, f"Session: {sid}\r\n").splitlines()[0])

t0 = time.time()
closed_at = None
next_rtcp = next_ka = 0
window, n = 10, 0
next_report = window
while time.time() - t0 < DUR:
    now = time.time() - t0
    if MODE == "rtcp" and now >= next_rtcp:
        rtcp.sendto(b"\x80\xc9\x00\x01" + struct.pack("!I", 0x12345678), (H, 60003))  # 빈 RR
        next_rtcp += 5
    if MODE == "keepalive" and now >= next_ka and now > 1:
        cseq[0] += 1
        s.sendall(f"GET_PARAMETER {U} RTSP/1.0\r\nCSeq: {cseq[0]}\r\nSession: {sid}\r\n\r\n".encode())
        next_ka += 30
    rl, _, _ = select.select([rtp, s] if closed_at is None else [rtp], [], [], 0.2)
    if rtp in rl:
        rtp.recv(2048)
        n += 1
    if s in rl and closed_at is None:
        try:
            data = s.recv(8192)
        except ConnectionResetError:
            data = b""
        if not data:
            closed_at = now
            print(f"  t={now:5.1f}s  server closed the RTSP connection")
        elif MODE == "keepalive":
            print(f"  t={now:5.1f}s  keep-alive reply: {data.decode(errors='replace').splitlines()[0]}")
    if now >= next_report:
        print(f"  t={next_report:3d}s  RTP in last {window}s: {n}")
        n = 0
        next_report += window
print("result:", f"closed by server at {closed_at:.1f}s" if closed_at else "connection still open")
