# RTCP 테스트: 서버가 보내는 SR, SDES, BYE를 확인하고, RR을 보내 서버가 읽는지 본다
#   python3 rtsp_rtcp.py [서버 로그 파일]   (로그 파일이 있으면 RR 해석 결과도 확인)
import os, random, re, select, socket, struct, sys, threading, time

H, U = "127.0.0.1", "rtsp://127.0.0.1:8554/"
LOG = sys.argv[1] if len(sys.argv) > 1 else None
fails = 0


def check(name, ok, info=""):
    global fails
    fails += not ok
    print(("[통과] " if ok else "[실패] ") + name, info, flush=True)


def parse(d):
    out, pos = {}, 0
    while pos < len(d):
        b, t, w = struct.unpack("!BBH", d[pos:pos + 4])
        assert b >> 6 == 2 and pos + (w + 1) * 4 <= len(d), "형식 오류"
        out[t] = d[pos:pos + (w + 1) * 4]
        pos += (w + 1) * 4
    return out


class C:
    def __init__(self, port):
        self.port, self.cseq, self.sid, self.rtp, self.rtcp = port, 0, "", [], []
        self.u, self.r = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in "ab"]
        self.u.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        self.u.bind(("0.0.0.0", port)); self.r.bind(("0.0.0.0", port + 1))
        self.s = socket.create_connection((H, 8554)); self.s.settimeout(10)
        threading.Thread(target=self.loop, daemon=True).start()

    def loop(self):
        while True:
            for x in select.select([self.u, self.r], [], [])[0]:
                d, src = x.recvfrom(4096)
                if x is self.u:
                    self.rtp.append((time.time(), *struct.unpack("!HII", d[2:12]), len(d) - 12))
                else:
                    self.rtcp.append((time.time(), parse(d), src, len(self.rtp)))

    def req(self, m, e=""):
        self.cseq += 1
        self.s.sendall((f"{m} {U}{'trackID=0' if m == 'SETUP' else ''} RTSP/1.0\r\nCSeq: {self.cseq}\r\n"
                        + (f"Session: {self.sid}\r\n" if self.sid else "") + e + "\r\n").encode())
        return self.s.recv(8192).decode()

    def start(self):
        r = self.req("SETUP", f"Transport: RTP/AVP;unicast;client_port={self.port}-{self.port + 1}\r\n")
        self.sid = re.search(r"Session: (\w+)", r).group(1)
        return self.req("PLAY").split()[1]

    def rr(self, ssrc, frac=64, lost=100, jitter=900, lsr=0, dlsr=0):
        self.r.sendto(struct.pack("!BBHIIIIIII", 0x81, 201, 7, 9, ssrc, frac << 24 | lost, 1, jitter, lsr, dlsr), (H, 60003))


def sr(p):
    _, _, _, ssrc, sec, frac, ts, pk, by = struct.unpack("!BBHIIIIII", p[200])
    return ssrc, sec - 2208988800 + frac / 2 ** 32, ts, pk, by, (sec & 0xFFFF) << 16 | frac >> 16


def log_tail(n):
    time.sleep(0.5)
    return open(LOG, "rb").read()[n:].decode(errors="replace") if LOG else ""


a = C(51200)
a.start()
time.sleep(25)
srs = [x for x in a.rtcp if 200 in x[1]]
v = [sr(x[1]) for x in srs]
gap = [y[0] - x[0] for x, y in zip(srs, srs[1:])]
check("재생하면 8초 안에 첫 SR이 온다", bool(srs) and srs[0][0] - a.rtp[0][0] < 8, f"{srs[0][0] - a.rtp[0][0]:.2f}초")
check("SR 간격이 2.5~7.5초", len(gap) >= 2 and all(2.4 < g < 7.8 for g in gap), [round(g, 1) for g in gap])
check("출발지가 60003번", all(x[2] == (H, 60003) for x in a.rtcp))
check("SSRC가 영상과 같다", {x[0] for x in v} == {p[3] for p in a.rtp})
check("시각이 실제 시각과 같다", all(abs(t[1] - x[0]) < 0.05 for t, x in zip(v, srs)))
exact = []
for t, x in zip(v, srs):
    exact.append(min(abs(t[3] - k) for k in range(x[3] - 3, x[3] + 4)))
check("보낸 패킷 수가 받은 수와 맞다", max(exact) == 0, [(t[3], x[3]) for t, x in zip(v, srs)])
check("보낸 바이트 수가 맞다", sum(p[4] for p in a.rtp[:v[-1][3]]) == v[-1][4], v[-1][4])
drift = [((y[2] - x[2]) / 90000) - (y[1] - x[1]) for x, y in zip(v, v[1:])]
check("SR 사이의 영상 시각과 실제 시각이 같이 흐른다(50ms 안)", all(abs(d) < 0.05 for d in drift), [f"{d * 1000:.0f}ms" for d in drift])
off = []
for t in v:
    p = max((p for p in a.rtp if p[2] <= t[2]), key=lambda p: p[2])
    off.append(t[1] - (p[0] + (t[2] - p[2]) / 90000))
check("SR의 영상 시각이 실제 도착한 영상과 맞다(60ms 안)", all(abs(o) < 0.06 for o in off), [f"{o * 1000:.0f}ms" for o in off])
check("SDES 이름이 있다", all(b"rtsp_server@127.0.0.1" in x[1][202] for x in a.rtcp))
check("재생 중에는 BYE가 없다", not any(203 in x[1] for x in a.rtcp))

ssrc = v[-1][0]
if LOG:
    x = srs[-1]
    n = os.path.getsize(LOG)
    a.rr(ssrc, lsr=v[-1][5], dlsr=int((time.time() - x[0]) * 65536))
    t = log_tail(n)
    m = re.search(r"손실 25.0% \(누적 100개\), 지터 10.0ms, 왕복 ([\d.]+)ms", t)
    check("RR을 읽어 손실, 지터, 왕복 시간을 기록한다", bool(m) and float(m.group(1)) < 20, m and m.group(0))
    n = os.path.getsize(LOG)
    a.rr(ssrc)
    check("SR을 받기 전의 RR은 왕복 '측정 전'", "왕복 측정 전" in log_tail(n))
    n = os.path.getsize(LOG)
    a.rr(ssrc ^ 1)
    o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    o.sendto(struct.pack("!BBHIIIIIII", 0x81, 201, 7, 9, ssrc, 0, 1, 1, 0, 0), (H, 60003))
    check("다른 스트림이나 다른 포트의 RR은 무시한다", "[RTCP]" not in log_tail(n))
for _ in range(3000):
    d = bytearray(random.randbytes(random.randint(0, 200)))
    if d and random.random() < .7:
        d[0] = 0x80 | (d[0] & 0x1F)
        if len(d) > 4:
            d[1] = random.choice([200, 201, 202, 203]); d[2] = 0
    a.r.sendto(bytes(d), (H, 60003))
time.sleep(1)
n = len(a.rtp)
time.sleep(2)
check("이상한 RTCP 3000개를 보내도 재생이 이어진다", len(a.rtp) - n > 100)

b = C(51210)
b.start(); time.sleep(9)
check("시청자마다 SSRC가 다르다", sr(b.rtcp[0][1])[0] != ssrc)
na = len(a.rtcp)
b.req("TEARDOWN"); time.sleep(1)
check("TEARDOWN하면 그 시청자에게 BYE가 온다", 203 in b.rtcp[-1][1] and struct.unpack("!I", b.rtcp[-1][1][203][4:8])[0] == sr(b.rtcp[0][1])[0])
check("다른 시청자에게는 BYE가 가지 않는다", not any(203 in x[1] for x in a.rtcp))

a.req("PAUSE")
time.sleep(0.5)
n = len(a.rtcp)
time.sleep(16)
p = a.rtcp[n:]
check("멈춘 동안에는 RTCP를 보내지 않는다", len(p) == 0, len(p))
n = len(a.rtcp)
a.req("PLAY"); time.sleep(10)
q = [x for x in a.rtcp[n:] if 200 in x[1]]
check("다시 재생하면 SR이 오고 수가 이어진다", bool(q) and abs(sr(q[0][1])[3] - q[0][3]) <= 3 and sr(q[0][1])[0] == ssrc, q and (sr(q[0][1])[3], q[0][3]))
a.s.close(); time.sleep(2)
check("갑자기 끊겨도 BYE를 보낸다", 203 in a.rtcp[-1][1])
print("실패", fails, "개")
sys.exit(fails > 0)
