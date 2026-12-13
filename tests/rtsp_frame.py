# TCP 메시지 경계 테스트: 잘려 오는 요청, 붙어 오는 요청, 본문, 큰 요청, CSeq 없음
import re
import socket
import time

H = "100.106.7.42"
U = "rtsp://100.106.7.42:8554/"


def run(name, chunks, expect):
    s = socket.create_connection((H, 8554))
    s.settimeout(0.3)
    data = b""
    closed = ""
    try:
        for c in chunks:
            s.sendall(c.encode())
            time.sleep(0.5)
        end = time.time() + 1.5
        while time.time() < end:
            try:
                d = s.recv(65536)
                if not d:
                    closed = ", closed"
                    break
                data += d
            except socket.timeout:
                pass
    except (ConnectionResetError, BrokenPipeError):
        closed = ", reset by server"
    s.close()
    txt = data.decode(errors="replace")
    got = []
    for m in re.finditer(r"RTSP/1\.0 (\d{3})[^\r]*\r\n(?:CSeq: (\d+))?", txt):
        got.append(m.group(1) + "(" + (m.group(2) or "-") + ")")
    print(f"{name:26} expect {expect:16} got: {', '.join(got) or '(no reply)'}{closed}")


run("1 split in two reads", [f"OPTIONS {U} RTSP/1.0\r\nCS", "eq: 1\r\n\r\n"], "200(1)")
run("2 two requests at once",
    [f"OPTIONS {U} RTSP/1.0\r\nCSeq: 2\r\n\r\nDESCRIBE {U} RTSP/1.0\r\nCSeq: 3\r\n\r\n"], "200(2), 200(3)")
run("3 no CSeq", [f"OPTIONS {U} RTSP/1.0\r\n\r\n"], "400(-)")
run("4 body + next request",
    [f"GET_PARAMETER {U} RTSP/1.0\r\nCSeq: 4\r\nContent-Type: text/parameters\r\nContent-Length: 10\r\n\r\n"
     f"position\r\nOPTIONS {U} RTSP/1.0\r\nCSeq: 5\r\n\r\n"], "200(4), 200(5)")
run("5 3KB request", [f"OPTIONS {U} RTSP/1.0\r\nUser-Agent: {'x' * 3000}\r\nCSeq: 6\r\n\r\n"], "200(6)")
run("6 leading blank line", [f"\r\nOPTIONS {U} RTSP/1.0\r\nCSeq: 7\r\n\r\n"], "200(7)")
run("7 70KB with no end", [f"OPTIONS {U} RTSP/1.0\r\nCSeq: 8\r\nX-Junk: {'x' * 70000}"], "400(-), closed")
run("8 bad Content-Length", [f"OPTIONS {U} RTSP/1.0\r\nCSeq: 9\r\nContent-Length: abc\r\n\r\n"], "400(-), closed")
