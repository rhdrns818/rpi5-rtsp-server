# 동시 시청 테스트 (17번)
#   python3 rtsp_viewers.py basic   : A, B, C가 시간차로 들어왔다 나간다 (TEARDOWN / 갑자기 끊기)
#   python3 rtsp_viewers.py eight   : 8명이 거의 동시에 PLAY, 9번째는 503
#   python3 rtsp_viewers.py silent  : A는 keep-alive, B는 침묵 -> B만 60초 뒤에 정리돼야 한다
import re
import select
import socket
import struct
import sys
import threading
import time

H = "127.0.0.1"
U = f"rtsp://{H}:8554/"


class Viewer:
    def __init__(self, name, port):
        self.name, self.port, self.cseq, self.sid = name, port, 0, ""
        self.first, self.last_seq, self.n, self.gaps, self.ssrc = None, None, 0, 0, set()
        self.src, self.t_play, self.t_first, self.t_last = None, 0, 0, 0
        self.run = True
        self.rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.rtp.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        self.rtp.bind(("0.0.0.0", port))
        self.s = socket.create_connection((H, 8554))
        self.s.settimeout(8)

    def req(self, m, u, e=""):
        self.cseq += 1
        sess = f"Session: {self.sid}\r\n" if self.sid else ""
        self.s.sendall(f"{m} {u} RTSP/1.0\r\nCSeq: {self.cseq}\r\n{sess}{e}\r\n".encode())
        return self.s.recv(8192).decode(errors="replace")

    def play(self):
        r = self.req("SETUP", U + "trackID=0", f"Transport: RTP/AVP;unicast;client_port={self.port}-{self.port + 1}\r\n")
        m = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M)
        if m:
            self.sid = m.group(1).strip()
        threading.Thread(target=self.recv, daemon=True).start()
        p = self.req("PLAY", U)
        self.t_play = time.time()
        info = re.search(r"seq=\d+;rtptime=\d+", p)
        print(f"  [{self.name}] SETUP {r.split()[1]}  PLAY {p.split()[1]}  RTP-Info {info.group(0) if info else '-'}", flush=True)

    def recv(self):
        while self.run:
            if not select.select([self.rtp], [], [], 0.2)[0]:
                continue
            pkt, src = self.rtp.recvfrom(2048)
            seq, ts, ssrc = struct.unpack("!HII", pkt[2:12])
            self.t_last = time.time()
            if self.first is None:
                self.first = (seq, ts, pkt[12] & 0x1F)
                self.src, self.t_first = src, self.t_last
            else:
                self.gaps += (seq - self.last_seq - 1) & 0xFFFF
            self.last_seq = seq
            self.ssrc.add(ssrc)
            self.n += 1

    def report(self):
        if self.first is None:
            print(f"  [{self.name}] RTP 0")
            return
        print(f"  [{self.name}] RTP {self.n}  lost {self.gaps}  first(seq,ts,nal)={self.first}  from {self.src[0]}:{self.src[1]}"
              f"  wait {self.t_first - (self.t_play or self.t_first):.2f}s  ssrc {len(self.ssrc)}", flush=True)

    def rate(self, sec=2):
        a = self.n
        time.sleep(sec)
        return (self.n - a) / sec


mode = sys.argv[1]
if mode == "basic":
    A = Viewer("A", 51000)
    A.play()
    time.sleep(2)
    B = Viewer("B", 51010)
    B.play()
    time.sleep(1.3)
    C = Viewer("C", 51020)
    C.play()
    time.sleep(3)
    print("all three:", f"A={A.rate():.0f}/s")
    print("A TEARDOWN ->", A.req("TEARDOWN", U).split()[1])
    print(f"after A left: B={B.rate():.0f}/s C={C.rate():.0f}/s, A last packet {time.time() - A.t_last:.1f}s ago")
    C.s.close()  # TEARDOWN 없이 끊기
    print(f"after C dropped: B={B.rate():.0f}/s")
    print("B TEARDOWN ->", B.req("TEARDOWN", U).split()[1])
    time.sleep(1.5)
    n = B.n
    time.sleep(1)
    print("after everyone left: B still receiving" if B.n != n else "after everyone left: stopped")
    for v in (A, B, C):
        v.report()
    for v in (A, B, C):
        v.run = False
    D = Viewer("D", 51030)
    D.play()
    time.sleep(2)
    D.req("TEARDOWN", U)
    D.report()
elif mode == "eight":
    vs = [Viewer(str(i + 1), 52000 + 10 * i) for i in range(8)]
    ts = [threading.Thread(target=v.play) for v in vs]
    [t.start() for t in ts]
    [t.join() for t in ts]
    x = socket.create_connection((H, 8554))
    x.settimeout(3)
    print("  9th ->", x.recv(200).decode().splitlines()[0])
    time.sleep(8)
    ts = [threading.Thread(target=v.req, args=("TEARDOWN", U)) for v in vs]
    [t.start() for t in ts]
    [t.join() for t in ts]
    for v in vs:
        v.report()
else:
    A = Viewer("A", 53000)
    A.play()
    B = Viewer("B", 53010)
    B.play()
    t0 = time.time()
    while time.time() - t0 < 75:
        time.sleep(15)
        A.req("GET_PARAMETER", U)
        now = time.time()
        print(f"  t={now - t0:3.0f}s  A last RTP {now - A.t_last:.1f}s ago, B last RTP {now - B.t_last:.1f}s ago", flush=True)
    print("A TEARDOWN ->", A.req("TEARDOWN", U).split()[1])
    A.report()
    B.report()
