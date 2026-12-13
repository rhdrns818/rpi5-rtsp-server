# 세션 상태 테스트: 순서가 틀린 요청, 잘못된 Session ID
import re
import socket
import time

H = "100.106.7.42"
U = "rtsp://100.106.7.42:8554/"
SETUP_TR = "Transport: RTP/AVP;unicast;client_port=50000-50001\r\n"


class Conn:
    def __init__(self):
        self.s = socket.create_connection((H, 8554))
        self.s.settimeout(1.5)
        self.cseq = 0

    def req(self, method, extra=""):
        self.cseq += 1
        self.s.sendall(f"{method} {U} RTSP/1.0\r\nCSeq: {self.cseq}\r\n{extra}\r\n".encode())
        try:
            r = self.s.recv(4096).decode(errors="replace")
        except socket.timeout:
            return "(no reply)", None
        status = r.split("\r\n")[0].replace("RTSP/1.0 ", "")
        m = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M)
        return status, (m.group(1).strip() if m else None)

    def close(self):
        self.s.close()


def show(name, result, expect):
    status, sess = result
    print(f"{name:34} expect {expect:30} got: {status}" + (f"  [Session: {sess}]" if sess else ""))


# A. SETUP 없이 바로 PLAY
c = Conn()
show("A. PLAY without SETUP", c.req("PLAY", "Session: 12345678\r\n"), "455 Method Not Valid in This State")
c.close()
time.sleep(1)

# B. SETUP 후 다른 Session ID로 PLAY / TEARDOWN
c = Conn()
_, sid = c.req("SETUP", SETUP_TR)
print(f"{'   (SETUP gave Session)':34} {sid}")
show("B1. PLAY with wrong Session", c.req("PLAY", "Session: 99999999\r\n"), "454 Session Not Found")
show("B2. PLAY with no Session header", c.req("PLAY"), "454 Session Not Found")
show("B3. TEARDOWN with wrong Session", c.req("TEARDOWN", "Session: 99999999\r\n"), "454 Session Not Found")
show("B4. PLAY with correct Session", c.req("PLAY", f"Session: {sid}\r\n"), "200 OK")
show("B5. PLAY again (already playing)", c.req("PLAY", f"Session: {sid}\r\n"), "200 OK, no 2nd thread")
show("B6. TEARDOWN with correct Session", c.req("TEARDOWN", f"Session: {sid}\r\n"), "200 OK")
c.close()
time.sleep(1)

# C. 두 연결이 서로 다른 Session ID를 받는지
ids = []
for _ in range(2):
    c = Conn()
    ids.append(c.req("SETUP", SETUP_TR)[1])
    c.close()
    time.sleep(0.5)
print(f"{'C. Session IDs of 2 connections':34} expect {'different':30} got: {ids[0]} / {ids[1]}")
