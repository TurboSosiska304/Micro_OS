#!/usr/bin/env python3
"""A tiny MQTT 3.1.1 broker for the e2e reconnect gate.

It speaks just enough of the protocol for one client: CONNECT/CONNACK,
SUBSCRIBE/SUBACK, PUBLISH QoS 0/1, PINGREQ/PINGRESP and DISCONNECT. The
script is used by `tools/x86_net_smoke.py` and can also run alone.

The reconnect gate: accept a client, record its publish, drop the
connection on purpose, accept the client again, record the restored
subscription and the second publish.
"""

from __future__ import annotations

import argparse
import select
import socket
import threading
import time


def encode_varint(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value % 128
        value //= 128
        if value > 0:
            byte |= 0x80
        out.append(byte)
        if value == 0:
            return bytes(out)


def decode_varint(data: bytes, offset: int):
    multiplier = 1
    value = 0
    for i in range(4):
        if offset + i >= len(data):
            return None, offset
        byte = data[offset + i]
        value += (byte & 0x7F) * multiplier
        if (byte & 0x80) == 0:
            return value, offset + i + 1
        multiplier *= 128
    return None, offset


class MqttBroker(threading.Thread):
    """A single-client MQTT broker that records what happened."""

    def __init__(self, host: str = "127.0.0.1", port: int = 0) -> None:
        super().__init__(daemon=True)
        self.server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.server.bind((host, port))
        self.server.listen(4)
        self.server.settimeout(0.5)
        self.port = self.server.getsockname()[1]
        self.stop_event = threading.Event()
        self.lock = threading.Lock()
        self.events: list[tuple] = []
        self.publishes: list[dict] = []
        self.connects = 0
        self.subscribes: list[dict] = []
        self.drop_after_publish = None  # payload bytes that triggers a drop
        self.dropped = 0

    def record(self, *event) -> None:
        with self.lock:
            self.events.append(event)

    def close(self) -> None:
        self.stop_event.set()
        try:
            self.server.close()
        except OSError:
            pass

    def run(self) -> None:
        while not self.stop_event.is_set():
            try:
                conn, _ = self.server.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                self.handle_client(conn)
            except OSError:
                pass
            finally:
                try:
                    conn.close()
                except OSError:
                    pass

    def recv_exact(self, conn: socket.socket, n: int) -> bytes | None:
        buf = bytearray()
        while len(buf) < n:
            try:
                chunk = conn.recv(n - len(buf))
            except socket.timeout:
                if self.stop_event.is_set():
                    return None
                continue
            except OSError:
                return None
            if not chunk:
                return None
            buf.extend(chunk)
        return bytes(buf)

    def read_packet(self, conn: socket.socket):
        head = self.recv_exact(conn, 1)
        if head is None:
            return None
        header = head[0]
        multiplier = 1
        remaining = 0
        for _ in range(4):
            b = self.recv_exact(conn, 1)
            if b is None:
                return None
            byte = b[0]
            remaining += (byte & 0x7F) * multiplier
            if (byte & 0x80) == 0:
                break
            multiplier *= 128
        else:
            return None
        body = b""
        if remaining > 0:
            body = self.recv_exact(conn, remaining)
            if body is None:
                return None
        return header >> 4, header & 0x0F, body

    def send_packet(self, conn: socket.socket, ptype: int, flags: int, body: bytes) -> None:
        conn.sendall(bytes([(ptype << 4) | flags]) + encode_varint(len(body)) + body)

    def handle_client(self, conn: socket.socket) -> None:
        conn.settimeout(0.5)
        packet = self.read_packet(conn)
        if packet is None:
            return
        ptype, _, body = packet
        if ptype != 1:  # CONNECT
            return
        with self.lock:
            self.connects += 1
            n = self.connects
        self.record("connect", n)
        # CONNACK: accepted, session present 0
        self.send_packet(conn, 2, 0, b"\x00\x00")

        while not self.stop_event.is_set():
            packet = self.read_packet(conn)
            if packet is None:
                return
            ptype, flags, body = packet

            if ptype == 3:  # PUBLISH
                if len(body) < 2:
                    return
                topic_len = (body[0] << 8) | body[1]
                if 2 + topic_len > len(body):
                    return
                topic = body[2:2 + topic_len].decode("utf-8", errors="replace")
                qos = (flags >> 1) & 0x03
                pos = 2 + topic_len
                packet_id = None
                if qos > 0:
                    if pos + 2 > len(body):
                        return
                    packet_id = (body[pos] << 8) | body[pos + 1]
                    pos += 2
                payload = body[pos:]
                info = {
                    "topic": topic,
                    "payload": payload,
                    "qos": qos,
                    "connect": n,
                }
                with self.lock:
                    self.publishes.append(info)
                self.record("publish", topic, payload, qos, n)
                if qos == 1 and packet_id is not None:
                    self.send_packet(conn, 4, 0, bytes([packet_id >> 8, packet_id & 0xFF]))
                if self.drop_after_publish is not None and payload == self.drop_after_publish:
                    with self.lock:
                        self.dropped += 1
                    self.record("drop", n)
                    try:
                        conn.shutdown(socket.SHUT_RDWR)
                    except OSError:
                        pass
                    return

            elif ptype == 8:  # SUBSCRIBE
                if len(body) < 5:
                    return
                packet_id = (body[0] << 8) | body[1]
                pos = 2
                granted = bytearray()
                while pos + 2 <= len(body):
                    topic_len = (body[pos] << 8) | body[pos + 1]
                    pos += 2
                    if pos + topic_len + 1 > len(body):
                        return
                    topic = body[pos:pos + topic_len].decode("utf-8", errors="replace")
                    pos += topic_len
                    req_qos = body[pos]
                    pos += 1
                    with self.lock:
                        self.subscribes.append({"topic": topic, "qos": req_qos, "connect": n})
                    self.record("subscribe", topic, req_qos, n)
                    granted.append(min(req_qos, 1))
                self.send_packet(conn, 9, 0, bytes([packet_id >> 8, packet_id & 0xFF]) + bytes(granted))

            elif ptype == 12:  # PINGREQ
                self.send_packet(conn, 13, 0, b"")

            elif ptype == 14:  # DISCONNECT
                self.record("disconnect", n)
                return

            else:
                # Ignore PUBACK/SUBACK/etc. from strange clients.
                pass

    def wait_for(self, predicate, timeout: float = 30.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            with self.lock:
                if predicate():
                    return True
            time.sleep(0.05)
        return False

    def has_publish(self, payload: bytes, connect: int | None = None) -> bool:
        with self.lock:
            for p in self.publishes:
                if p["payload"] == payload and (connect is None or p["connect"] == connect):
                    return True
        return False

    def has_subscribe(self, connect: int | None = None) -> bool:
        with self.lock:
            for s in self.subscribes:
                if connect is None or s["connect"] == connect:
                    return True
        return False


def main() -> int:
    parser = argparse.ArgumentParser(description="Tiny MQTT broker for e2e tests")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1883)
    parser.add_argument("--drop-after", default="phase1",
                        help="drop connection after receiving this payload")
    args = parser.parse_args()

    broker = MqttBroker(args.host, args.port)
    broker.drop_after_publish = args.drop_after.encode("utf-8")
    broker.start()
    print(f"mqtt_broker: listening on {args.host}:{broker.port}", flush=True)
    try:
        while broker.is_alive():
            broker.join(timeout=1.0)
    except KeyboardInterrupt:
        pass
    finally:
        broker.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
