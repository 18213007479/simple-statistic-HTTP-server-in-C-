#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
stress_demo.py —— 答辩现场一键演示脚本（并发压测 + 路径穿越拦截 + 日志抽查）

用法（先双击 run.bat 启动服务器，再开一个终端运行）：
    python tests/stress_demo.py
    python tests/stress_demo.py 8080 100
"""
import os
import sys
import socket
import threading
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8080
CONCURRENCY = int(sys.argv[2]) if len(sys.argv) > 2 else 100
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOG_PATH = os.path.join(REPO, "access.log")


def send_raw(payload):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=3.0)
    try:
        s.sendall(payload)
        chunks = []
        while True:
            b = s.recv(65536)
            if not b:
                break
            chunks.append(b)
        raw = b"".join(chunks)
    finally:
        s.close()
    head = raw.split(b"\r\n\r\n", 1)[0]
    first = head.split(b"\r\n", 1)[0]
    try:
        return int(first.split(b" ")[1]), len(raw)
    except (IndexError, ValueError):
        return 0, len(raw)


def demo_concurrency():
    print("\n[1/3] 并发压测：%d 个并发连接同时请求 / ..." % CONCURRENCY)
    ok = [0]
    lock = threading.Lock()
    req = ("GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n"
           "Connection: close\r\n\r\n" % PORT).encode("ascii")

    def worker():
        try:
            code, size = send_raw(req)
            if code == 200 and size > 0:
                with lock:
                    ok[0] += 1
        except OSError:
            pass

    ts = [threading.Thread(target=worker) for _ in range(CONCURRENCY)]
    t0 = time.time()
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    cost = time.time() - t0
    print("  结果：%d / %d 成功，耗时 %.3f 秒" % (ok[0], CONCURRENCY, cost))


def demo_traversal():
    print("\n[2/3] 路径穿越攻击样本拦截测试：")
    samples = [
        "/../outside.txt",
        "/../../windows/win.ini",
        "/%2e%2e/outside.txt",
        "/%2e%2e%2foutside.txt",
        "/..%5cwindows/win.ini",
        "/..\\windows/win.ini",
        "/sub/../../etc/passwd",
        "/sub%2f..%2f..%2fetc/passwd",
        "/a.txt%00.jpg",
        "/note.txt.",
        "/CON",
        "/NUL.txt",
    ]
    for p in samples:
        req = ("GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n"
               "Connection: close\r\n\r\n" % (p, PORT)).encode("latin-1")
        code, _ = send_raw(req)
        print("  %-30s -> HTTP %d" % (p, code))


def demo_log():
    print("\n[3/3] 访问日志最近 8 条记录（%s）：" % LOG_PATH)
    if not os.path.exists(LOG_PATH):
        print("  找不到日志文件（如果启动时用了其他 -l 路径请手动查看）")
        return
    with open(LOG_PATH, "r", encoding="utf-8", errors="replace") as f:
        lines = [ln.rstrip("\r\n") for ln in f if ln.strip() and not ln.startswith("#")]
    for ln in lines[-8:]:
        print("  " + ln)


if __name__ == "__main__":
    print("=== MiniHttpd 答辩现场验收演示（端口 %d）===" % PORT)
    demo_concurrency()
    demo_traversal()
    demo_log()
