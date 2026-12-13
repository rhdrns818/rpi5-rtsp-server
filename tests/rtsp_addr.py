# 접속 주소별 테스트: 어느 서버 주소로 접속하든, RTP가 그 주소:server_port에서 와야 한다
#   python3 rtsp_addr.py <서버 주소> ...
import re
import socket
import sys
import time

for host in sys.argv[1:]:
    U = f"rtsp://{host}:8554/"
    rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    rtp.bind(("0.0.0.0", 50000))
    rtp.settimeout(4)
    s = socket.create_connection((host, 8554))
    s.settimeout(3)
    cseq = [0]

    def req(m, u, e=""):
        cseq[0] += 1
        s.sendall(f"{m} {u} RTSP/1.0\r\nCSeq: {cseq[0]}\r\n{e}\r\n".encode())
        time.sleep(0.3)
        return s.recv(8192).decode(errors="replace")

    d = req("DESCRIBE", U, "Accept: application/sdp\r\n")
    o_line = re.search(r"^o=.*$", d, re.M).group(0).strip()
    r = req("SETUP", U + "trackID=0", "Transport: RTP/AVP;unicast;client_port=50000-50001\r\n")
    status = r.splitlines()[0]
    sid = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M)
    result = f"SETUP {status}"
    if sid:
        sid = sid.group(1).strip()
        req("PLAY", U, f"Session: {sid}\r\n")
        try:
            _, src = rtp.recvfrom(2048)
            ok = "OK" if src == (host, 60002) else "MISMATCH"
            result = f"first RTP from {src[0]}:{src[1]}  -> {ok}"
        except socket.timeout:
            result = "no RTP packet within 4s  -> FAIL"
        req("TEARDOWN", U, f"Session: {sid}\r\n")
    s.close()
    rtp.close()
    print(f"connect to {host:16} SDP [{o_line}]  {result}")
    time.sleep(1.5)
