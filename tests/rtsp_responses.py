# DESCRIBE / SETUP / PLAY 응답 전문 출력 + 첫 RTP 패킷의 seq/timestamp 확인
import re
import socket
import struct
import time

H = "100.106.7.42"
U = "rtsp://100.106.7.42:8554/"
RTP_PORT = 50000

rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtp.bind(("0.0.0.0", RTP_PORT))
rtp.settimeout(5)

s = socket.create_connection((H, 8554))
s.settimeout(2)
cseq = 0


def req(method, url, extra=""):
    global cseq
    cseq += 1
    s.sendall(f"{method} {url} RTSP/1.0\r\nCSeq: {cseq}\r\n{extra}\r\n".encode())
    time.sleep(0.3)
    r = s.recv(8192).decode(errors="replace")
    print(f"----- {method} {url}\n{r.rstrip()}\n")
    return r


d = req("DESCRIBE", U, "Accept: application/sdp\r\n")
base = (re.search(r"^Content-Base:\s*(\S+)", d, re.M) or [None, U])[1]
ctrl = re.search(r"^a=control:(\S+)", d.split("m=video")[-1], re.M)
track = (base + ctrl.group(1)) if ctrl and not ctrl.group(1).startswith("rtsp://") else (ctrl.group(1) if ctrl else base)

r = req("SETUP", track, f"Transport: RTP/AVP;unicast;client_port={RTP_PORT}-{RTP_PORT + 1}\r\n")
sid = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M).group(1).strip()
req("PLAY", base, f"Session: {sid}\r\nRange: npt=0.000-\r\n")

try:
    pkt, src = rtp.recvfrom(2048)
    v_p_x_cc, m_pt, seq, ts, ssrc = struct.unpack("!BBHII", pkt[:12])
    print(f"----- first RTP packet from {src[0]}:{src[1]}  seq={seq} timestamp={ts} ssrc={ssrc:08X} pt={m_pt & 0x7F}")
except socket.timeout:
    print("----- no RTP packet within 5s")

req("TEARDOWN", base, f"Session: {sid}\r\n")
s.close()
