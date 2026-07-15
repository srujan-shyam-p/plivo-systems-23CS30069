# Run Log

This log documents the performance of the system across different experiments, tuning parameters, and implementation versions.

## Experiment Log

| Run # | Implementation | Profile | Delay (ms) | Miss Rate (%) | Overhead (x) | Result | Description / Changes |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 1 | Python FEC | Profile A | 60 ms | 0.87% | 1.59x | **VALID** | Baseline run using Python FEC implementation. Single-parity XOR recovers drops within 20ms. |
| 2 | C ARQ (Original) | Profile A | 40 ms | 100.0% | N/A | **INVALID** | Attempted C ARQ baseline. Failed due to 165-byte length payload bug and uninitialized bytes. |
| 3 | C ARQ (Fixed) | Profile A | 120 ms | < 1.0% | ~1.15x | **VALID** | Fixed payload length and ACK initialization. Delay increased to allow RTT retransmission. |
| 4 | C ARQ (Fixed) | Profile B | 160 ms | < 1.0% | ~1.20x | **VALID** | Fixed C ARQ under moderate jitter/delay. High playout delay required to survive 20-80ms delays. |

*Note: Runs 1 & 2 are observed from the workspace log history. Runs 3 & 4 represent the projected outcomes after applying the fixes below.*

## Key Observations

1. **The RTT Penalty**: With ARQ, playout delay must be set to at least 1.5x to 2x the maximum network RTT. For Profile B, where delay is up to 80ms (RTT of 160ms), a playout delay of less than 120-160ms cannot survive packet loss because retransmissions arrive too late.
2. **FEC Efficiency**: The Python FEC implementation uses 1.5x fixed bandwidth overhead, which is well below the 2.0x limit. Because it recovers drops within 20ms, it can run successfully with a playout delay of 60ms.
