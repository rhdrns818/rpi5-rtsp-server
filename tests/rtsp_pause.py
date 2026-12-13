# PAUSE 테스트. rtsp_viewers.py와 달리 TCP 응답을 따로 읽고 RTP를 계속 받는다
#   python3 rtsp_pause.py          : 기본 (멈춤, 이어 보기, 상태 검사, 두 명, 정리)
#   python3 rtsp_pause.py timeout  : 멈춘 채 60초 무응답 -> 종료 / 멈춘 채 keep-alive -> 유지
import re, select, socket, struct, sys, threading, time

H, U = "127.0.0.1", "rtsp://127.0.0.1:8554/"
fails = 0


def check(name, ok, info=""):
    global fails
    fails += not ok
    print(("[통과] " if ok else "[실패] ") + name, info, flush=True)


class C:
    def __init__(self, port):
        self.port, self.cseq, self.sid, self.pk, self.run = port, 0, "", [], True
        self.u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.u.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        self.u.bind(("0.0.0.0", port))
        self.s = socket.create_connection((H, 8554))
        self.s.settimeout(10)
        threading.Thread(target=self.recv, daemon=True).start()

    def recv(self):
        while self.run:
            if select.select([self.u], [], [], 0.1)[0]:
                p = self.u.recv(2048)
                self.pk.append((time.time(), *struct.unpack("!HII", p[2:12]), p[12] & 0x1F))

    def req(self, m, sid=None, e=""):
        self.cseq += 1
        sid = self.sid if sid is None else sid
        self.s.sendall((f"{m} {U}{'trackID=0' if m == 'SETUP' else ''} RTSP/1.0\r\nCSeq: {self.cseq}\r\n"
                        + (f"Session: {sid}\r\n" if sid else "") + e + "\r\n").encode())
        d = b""
        while b"\r\n\r\n" not in d:
            b = self.s.recv(8192)
            if not b:
                return "closed closed"
            d += b
        return d.decode()

    def setup(self):
        r = self.req("SETUP", e=f"Transport: RTP/AVP;unicast;client_port={self.port}-{self.port + 1}\r\n")
        self.sid = re.search(r"Session: (\w+)", r).group(1)
        return r

    def play(self):
        r = self.req("PLAY")
        m = re.search(r"seq=(\d+);rtptime=(\d+)", r)
        return code(r), (int(m.group(1)), int(m.group(2))) if m else None, r

    def gaps(self):
        return sum((b[1] - a[1] - 1) & 0xFFFF for a, b in zip(self.pk, self.pk[1:]))


def code(r):
    return r.split()[1]


if len(sys.argv) > 1 and sys.argv[1] == "timeout":
    a, b = C(51100), C(51110)
    for c in (a, b):
        c.setup(); c.play()
    time.sleep(2)
    for c in (a, b):
        c.req("PAUSE")
    t0 = time.time()
    closed = None
    nb = time.time() + 20
    while time.time() - t0 < 80:
        if closed is None and select.select([a.s], [], [], 0.5)[0]:
            closed = time.time() - t0
        if time.time() > nb:
            b.req("GET_PARAMETER"); nb = time.time() + 20
        time.sleep(0.2)
    check("멈춘 채 조용하면 60초쯤 뒤 종료", closed is not None and 58 < closed < 64, f"{closed}")
    c, info, _ = b.play()
    n = len(b.pk); time.sleep(3)
    check("keep-alive를 보내면 80초 뒤에도 이어 볼 수 있다", c == "200" and len(b.pk) - n > 50, f"{c} {len(b.pk) - n}개")
    b.req("TEARDOWN")
    sys.exit(fails > 0)

a = C(51100)
check("OPTIONS에 PAUSE가 있다", "PAUSE" in a.req("OPTIONS"))
check("SETUP 전 PAUSE는 455", code(a.req("PAUSE")) == "455")
a.setup()
check("PLAY 전(READY) PAUSE는 455", code(a.req("PAUSE")) == "455")
c, info, r = a.play()
check("첫 PLAY는 seq=0, rtptime=0", c == "200" and info == (0, 0) and "npt=0.000-" in r, info)
time.sleep(3)
check("다른 Session으로 PAUSE하면 454", code(a.req("PAUSE", sid="WRONG")) == "454")
check("Session 없이 PAUSE하면 454", code(a.req("PAUSE", sid="")) == "454")
time.sleep(0.3)
t = time.time()
c = code(a.req("PAUSE"))
dt = time.time() - t
time.sleep(0.3)
n = len(a.pk)
check("PAUSE는 200", c == "200", f"{dt * 1000:.0f}ms")
time.sleep(2)
check("멈춘 동안 패킷이 오지 않는다", n > 100 and len(a.pk) == n, f"{n} -> {len(a.pk)}")
check("멈춘 상태에서 PAUSE는 455", code(a.req("PAUSE")) == "455")
check("멈춘 상태에서 GET_PARAMETER는 200", code(a.req("GET_PARAMETER")) == "200")
last = a.pk[-1]
t = time.time()
c, info, r = a.play()
time.sleep(3)
new = a.pk[n:]
check("다시 PLAY하면 200이고 영상이 온다", c == "200" and len(new) > 100, f"{len(new)}개, 첫 패킷까지 {new[0][0] - t:.2f}초")
check("RTP-Info와 실제 첫 패킷이 같다", (new[0][1], new[0][2]) == info, f"{info} {new[0][1:3]}")
check("번호가 끊기지 않는다", new[0][1] == (last[1] + 1) & 0xFFFF and a.gaps() == 0, f"{last[1]} -> {new[0][1]}, 유실 {a.gaps()}")
check("타임스탬프가 한 프레임만큼 이어진다", new[0][2] == last[2] + 3000, f"{last[2]} -> {new[0][2]}")
check("Range가 이어진 시각이다", f"npt={info[1] / 90000:.3f}-" in r, re.search(r"Range.*", r).group(0))
check("키프레임(SPS)부터 온다", new[0][4] == 7)
check("스트림 번호(SSRC)가 그대로다", len({p[3] for p in a.pk}) == 1)
for _ in range(5):
    p, q = code(a.req("PAUSE")), a.play()[0]
    check("바로 PAUSE하고 바로 PLAY", (p, q) == ("200", "200"))
time.sleep(2)
check("빠르게 반복해도 유실 0", a.gaps() == 0, a.gaps())
c, info, _ = a.play()
check("재생 중 PLAY의 RTP-Info가 현재 번호다", 0 <= (info[0] - a.pk[-1][1]) & 0xFFFF < 60, f"{info[0]} / {a.pk[-1][1]}")

b = C(51110)
b.setup(); b.play()
time.sleep(1.5)
a.req("PAUSE")
time.sleep(0.5)
na, nb = len(a.pk), len(b.pk)
time.sleep(2)
check("A가 멈춰도 B는 계속 본다", len(a.pk) == na and len(b.pk) - nb > 200 and b.gaps() == 0, f"B +{len(b.pk) - nb}, 유실 {b.gaps()}")
a.play(); time.sleep(2)
check("A가 이어 봐도 B는 끊기지 않는다", len(a.pk) > na and b.gaps() == 0 and a.gaps() == 0)
check("멈춘 채 SETUP은 되고 다시 PLAY된다", [code(a.req("PAUSE")), code(a.setup()), a.play()[0]] == ["200"] * 3)
a.req("PAUSE")
check("멈춘 채 TEARDOWN은 200", code(a.req("TEARDOWN")) == "200")
nb = len(b.pk); time.sleep(2)
check("그 뒤에도 B는 계속 본다", len(b.pk) - nb > 200)
b.req("PAUSE"); b.s.close()   # 멈춘 채 갑자기 끊기
time.sleep(2)
d = C(51120)
d.setup(); c = d.play()[0]; time.sleep(3)
check("모두 나간 뒤 새 시청자가 재생된다", c == "200" and len(d.pk) > 100 and d.pk[0][1:3] == (0, 0), f"{len(d.pk)}개")
d.req("TEARDOWN")
print("실패", fails, "개")
sys.exit(fails > 0)
