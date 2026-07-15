#!/usr/bin/env python3
import os
import select
import socket
import struct
import sys
import time

PAYLOAD_BYTES = 160
HEADER_FMT = "!I"
FRAME_MS = 20.0
TYPE_DATA = 0
TYPE_PARITY = 1
DELIVER_ADDR = ("127.0.0.1", 47020)
FEEDBACK_ADDR = ("127.0.0.1", 47003)


def now():
    return time.time()


def parse_packet(data):
    if len(data) < 1 + 4:
        return None
    pkt_type = data[0]
    if pkt_type == TYPE_DATA:
        if len(data) != 1 + 4 + PAYLOAD_BYTES:
            return None
        seq = struct.unpack(HEADER_FMT, data[1:5])[0]
        return (TYPE_DATA, seq, data[5:])
    if pkt_type == TYPE_PARITY:
        if len(data) != 1 + 4 + 4 + PAYLOAD_BYTES:
            return None
        seq0 = struct.unpack(HEADER_FMT, data[1:5])[0]
        seq1 = struct.unpack(HEADER_FMT, data[5:9])[0]
        return (TYPE_PARITY, seq0, seq1, data[9:])
    return None


def build_ack(seq):
    return b"A" + struct.pack(HEADER_FMT, seq)


def main():
    try:
        t0 = float(os.environ["T0"])
        duration_s = float(os.environ["DURATION_S"])
        delay_ms = float(os.environ["DELAY_MS"])
    except KeyError:
        print("T0, DURATION_S, and DELAY_MS must be set", file=sys.stderr)
        return 1

    in_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    in_sock.bind(("127.0.0.1", 47002))
    in_sock.setblocking(False)

    player_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    received = {}
    parity = {}
    end_time = t0 + duration_s + 2.0

    while now() < end_time:
        rlist, _, _ = select.select([in_sock], [], [], 0.02)
        now_ts = now()

        if in_sock in rlist:
            try:
                data, _ = in_sock.recvfrom(65536)
            except BlockingIOError:
                data = b""
            if not data:
                continue
            print(f"receiver raw packet len={len(data)} first={data[:8].hex()}", flush=True)
            parsed = parse_packet(data)
            if not parsed:
                print(f"receiver parse failed len={len(data)} first={data[:8].hex()}", flush=True)
                continue

            if parsed[0] == TYPE_DATA:
                _, seq, payload = parsed
                if seq in received:
                    continue
                print(f"receiver got data {seq}", flush=True)
                received[seq] = payload
                deadline = t0 + delay_ms / 1000.0 + seq * FRAME_MS / 1000.0
                if now_ts <= deadline:
                    player_sock.sendto(struct.pack(HEADER_FMT, seq) + payload, DELIVER_ADDR)
                    print(f"receiver delivered data {seq}", flush=True)
                ack_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                ack_sock.sendto(build_ack(seq), FEEDBACK_ADDR)
                ack_sock.close()

                pair_base = seq & ~1
                other_seq = seq ^ 1
                if other_seq in parity:
                    other_type, p_seq0, p_seq1, p_payload = parity.pop(other_seq)
                    if p_seq0 == pair_base and p_seq1 == pair_base + 1:
                        other_payload = received.get(other_seq)
                        if other_payload is None:
                            recovered = bytes(x ^ y for x, y in zip(payload, p_payload))
                            received[other_seq] = recovered
                            deadline_o = t0 + delay_ms / 1000.0 + other_seq * FRAME_MS / 1000.0
                            if now_ts <= deadline_o:
                                player_sock.sendto(struct.pack(HEADER_FMT, other_seq) + recovered, DELIVER_ADDR)
                                print(f"receiver recovered and delivered {other_seq}", flush=True)
            else:
                _, seq0, seq1, p_payload = parsed
                pair_base = seq0
                target = seq0 if seq0 not in received else seq1
                print(f"receiver got parity {seq0}-{seq1}", flush=True)
                if target in received:
                    continue
                parity[target] = parsed
                other_seq = seq1 if target == seq0 else seq0
                if other_seq in received:
                    recovered = bytes(x ^ y for x, y in zip(received[other_seq], p_payload))
                    missing = target
                    received[missing] = recovered
                    deadline_m = t0 + delay_ms / 1000.0 + missing * FRAME_MS / 1000.0
                    if now_ts <= deadline_m:
                        player_sock.sendto(struct.pack(HEADER_FMT, missing) + recovered, DELIVER_ADDR)
                        print(f"receiver recovered and delivered {missing}", flush=True)
                    ack_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    ack_sock.sendto(build_ack(missing), FEEDBACK_ADDR)
                    ack_sock.close()

    return 0

    return 0


if __name__ == "__main__":
    sys.exit(main())
