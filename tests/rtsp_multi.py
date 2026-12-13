# 동시 접속 테스트: A가 재생 중일 때 B가 접속해 OPTIONS / DESCRIBE / SETUP / PLAY를 시도
import re
import socket
import struct
import threading
import time

H = "100.106.7.42"
U = "rtsp://100.106.7.42:8554/"


class Client:
    def __init__(self, name, rtp_port):
        self.name, self.rtp_port, self.cseq, self.sid = name, rtp_port, 0, None
        self.rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.rtp.bind(("0.0.0.0", rtp_port))
        self.rtp.settimeout(0.2)
        self.packets = 0
        self.first = None
        self.s = socket.create_connection((H, 8554))
        self.s.settimeout(3)

    def req(self, method, url, extra=""):
        self.cseq += 1
        sess = f"Session: {self.sid}\r\n" if self.sid else ""
        t0 = time.time()
        self.s.sendall(f"{method} {url} RTSP/1.0\r\nCSeq: {self.cseq}\r\n{sess}{extra}\r\n".encode())
        try:
            r = self.s.recv(8192).decode(errors="replace")
        except socket.timeout:
            print(f"  [{self.name}] {method:9} -> (no reply in 3s)")
            return ""
        m = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M)
        if m:
            self.sid = m.group(1).strip()
        extra_info = ""
        ri = re.search(r"^RTP-Info:\s*(\S+)", r, re.M)
        if ri:
            extra_info = "  " + ri.group(1).split(";", 1)[1]
        print(f"  [{self.name}] {method:9} -> {r.splitlines()[0]}  ({time.time() - t0:.2f}s){extra_info}")
        return r

    def play_all(self):
        self.req("OPTIONS", U)
        self.req("DESCRIBE", U, "Accept: application/sdp\r\n")
        self.req("SETUP", U + "trackID=0", f"Transport: RTP/AVP;unicast;client_port={self.rtp_port}-{self.rtp_port + 1}\r\n")
        self.req("PLAY", U, "Range: npt=0.000-\r\n")

    def count(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            try:
                pkt = self.rtp.recv(2048)
                self.packets += 1
                if self.first is None:
                    self.first = struct.unpack("!HI", pkt[2:8])
            except socket.timeout:
                pass


A = Client("A", 50000)
print("A starts playing")
A.play_all()
counter = threading.Thread(target=A.count, args=(8,))
counter.start()
time.sleep(1)

print("B connects while A is playing")
try:
    B = Client("B", 50010)
    B.play_all()
    B.count(4)
    print(f"  [B] RTP packets received in 4s: {B.packets}" + (f", first seq/ts={B.first}" if B.first else ""))
    B.req("TEARDOWN", U)
except Exception as e:
    print(f"  [B] {type(e).__name__}: {e}")

counter.join()
print(f"  [A] RTP packets received in 8s: {A.packets}")
A.req("TEARDOWN", U)

# A가 끝난 뒤에는 B(새 연결)가 스트림을 가져갈 수 있어야 한다
time.sleep(1)
print("After A's TEARDOWN, C connects and plays")
C = Client("C", 50020)
C.play_all()
C.count(3)
print(f"  [C] RTP packets received in 3s: {C.packets}")
C.req("TEARDOWN", U)
