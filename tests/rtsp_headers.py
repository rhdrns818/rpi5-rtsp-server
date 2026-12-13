# 헤더 처리 테스트: 헤더 이름 대소문자, 다른 헤더에 섞인 client_port, CSeq 공백
import re
import socket
import time

H = "100.106.7.42"
U = "rtsp://100.106.7.42:8554/"


def send(raw):
    s = socket.create_connection((H, 8554))
    s.settimeout(2)
    s.sendall(raw.encode())
    time.sleep(0.3)
    try:
        r = s.recv(4096).decode(errors="replace")
    except socket.timeout:
        r = ""
    s.close()
    return r


def field(r, name):
    m = re.search(rf"^{name}:\s*(.*?)\r?$", r, re.M | re.I)
    return m.group(1) if m else "(none)"


# 1. 소문자 cseq -> 응답 CSeq가 요청 값(5)과 같아야 한다
r = send(f"OPTIONS {U} RTSP/1.0\r\ncseq: 5\r\n\r\n")
print(f"1 lowercase 'cseq: 5'           expect CSeq 5        got: {r.splitlines()[0] if r else '(no reply)'} / CSeq {field(r, 'CSeq')}")

# 2. 대문자 CSEQ
r = send(f"OPTIONS {U} RTSP/1.0\r\nCSEQ: 6\r\n\r\n")
print(f"2 uppercase 'CSEQ: 6'           expect CSeq 6        got: CSeq {field(r, 'CSeq')}")

# 3. 다른 헤더 값에 client_port= 가 먼저 나옴 -> Transport 헤더의 값(50000)을 써야 한다
r = send(f"SETUP {U}trackID=0 RTSP/1.0\r\nCSeq: 7\r\nX-Debug: client_port=1111-1112\r\n"
         f"Transport: RTP/AVP;unicast;client_port=50000-50001\r\n\r\n")
print(f"3 X-Debug before Transport      expect 50000-50001   got: Transport {field(r, 'Transport')}")

# 4. 소문자 transport 헤더
r = send(f"SETUP {U}trackID=0 RTSP/1.0\r\nCSeq: 8\r\ntransport: RTP/AVP;unicast;client_port=50002-50003\r\n\r\n")
print(f"4 lowercase 'transport:'        expect 50002-50003   got: {r.splitlines()[0] if r else '(no reply)'} / Transport {field(r, 'Transport')}")

# 5. Transport 헤더 없이 다른 헤더에만 client_port -> 461이어야 한다
r = send(f"SETUP {U}trackID=0 RTSP/1.0\r\nCSeq: 9\r\nX-Debug: client_port=1111-1112\r\n\r\n")
print(f"5 no Transport, only X-Debug    expect 461           got: {r.splitlines()[0] if r else '(no reply)'}")
