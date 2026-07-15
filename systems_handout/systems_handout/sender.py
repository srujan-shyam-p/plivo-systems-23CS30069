#!/usr/bin/env python3
import os
import socket
import struct
import sys
import time

PAYLOAD_BYTES = 160
HEADER_FMT = "!I"
TYPE_DATA = 0
TYPE_PARITY = 1
SOURCE_ADDR = ("127.0.0.1", 47010)
RELAY_ADDR = ("127.0.0.1", 47001)


def now():
    return time.time()


def parse_source_frame(data):
    if len(data) < 4 + PAYLOAD_BYTES:
        return None, None
    seq = struct.unpack(HEADER_FMT, data[:4])[0]
    return seq, data[4:4 + PAYLOAD_BYTES]


def build_data_packet(seq, payload):
    return bytes([TYPE_DATA]) + struct.pack(HEADER_FMT, seq) + payload


def build_parity_packet(seq0, seq1, payload_xor):
    return (bytes([TYPE_PARITY]) + struct.pack(HEADER_FMT, seq0) +
            struct.pack(HEADER_FMT, seq1) + payload_xor)


def xor_payload(a, b):
    return bytes(x ^ y for x, y in zip(a, b))


def main():
    try:
        t0 = float(os.environ["T0"])
        duration_s = float(os.environ["DURATION_S"])
        _ = float(os.environ["DELAY_MS"])
    except KeyError:
        print("T0, DURATION_S, and DELAY_MS must be set", file=sys.stderr)
        return 1

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(SOURCE_ADDR)
    sock.setblocking(False)

    payloads = {}
    end_time = t0 + duration_s + 2.0

    while now() < end_time:
        try:
            data, _ = sock.recvfrom(1024)
        except BlockingIOError:
            time.sleep(0.001)
            continue

        seq, payload = parse_source_frame(data)
        if seq is None:
            continue
        if seq in payloads:
            continue

        print(f"sender got frame {seq}", flush=True)
        payloads[seq] = payload
        sock.sendto(build_data_packet(seq, payload), RELAY_ADDR)
        print(f"sender forwarded data {seq}", flush=True)

        pair_base = seq & ~1
        other_seq = pair_base + (1 if seq % 2 == 0 else 0)
        if other_seq in payloads and other_seq != seq:
            payload0 = payload if seq % 2 == 0 else payloads[other_seq]
            payload1 = payloads[other_seq] if seq % 2 == 0 else payload
            parity = xor_payload(payload0, payload1)
            sock.sendto(build_parity_packet(pair_base, pair_base + 1, parity), RELAY_ADDR)
            print(f"sender forwarded parity {pair_base}-{pair_base + 1}", flush=True)

    return 0


if __name__ == "__main__":
    sys.exit(main())
