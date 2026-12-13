# 카메라 점유 중 PLAY -> 503, 같은 세션에서 카메라 해제 후 PLAY 재시도 -> 200 + RTP
import re
import socket
import subprocess
import time

H = "127.0.0.1"
U = "rtsp://127.0.0.1:8554/"

rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtp.bind(("0.0.0.0", 50010))
rtp.settimeout(0.2)
s = socket.create_connection((H, 8554))
s.settimeout(8)
cseq = [0]


def req(m, u, e=""):
    cseq[0] += 1
    s.sendall(f"{m} {u} RTSP/1.0\r\nCSeq: {cseq[0]}\r\n{e}\r\n".encode())
    return s.recv(8192).decode(errors="replace")


def count_rtp(sec):
    n, end = 0, time.time() + sec
    while time.time() < end:
        try:
            rtp.recv(2048)
            n += 1
        except socket.timeout:
            pass
    return n


holder = subprocess.Popen(["rpicam-hello", "-t", "0", "-n"],
                          stdout=subprocess.DEVNULL, stderr=open("/tmp/rpicam.log", "w"))
time.sleep(3)
print("holder alive:", holder.poll() is None, "exit:", holder.poll())

r = req("SETUP", U + "trackID=0", "Transport: RTP/AVP;unicast;client_port=50010-50011\r\n")
sid = re.search(r"^Session:\s*([^;\r\n]+)", r, re.M).group(1).strip()
r = req("PLAY", U, f"Session: {sid}\r\n")
print("1st PLAY (busy):", r.splitlines()[0], "| RTP:", count_rtp(1))

holder.terminate()
holder.wait()
time.sleep(2)

r = req("PLAY", U, f"Session: {sid}\r\n")
print("2nd PLAY (free):", r.splitlines()[0], "| RTP:", count_rtp(2))
r = req("TEARDOWN", U, f"Session: {sid}\r\n")
print("TEARDOWN:", r.splitlines()[0])
