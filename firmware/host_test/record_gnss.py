#!/usr/bin/env python3
"""Codex 2026-12-05: loss-accounted dual GNSS UART recording over USB console.

Use ESP-IDF Python (pyserial installed):
    python host_test/record_gnss.py --port COM6 --seconds 1200 --label rooftop_static
Re-analyse without hardware: python host_test/record_gnss.py --replay DIR
All files stay local. The script does not change receiver settings or calibration.
"""
import argparse
import collections
import datetime as dt
import json
import re
import time
from pathlib import Path

ANSI = re.compile(rb"\x1b\[[0-9;]*m")
RECORD = re.compile(rb"RAW1 (\d+) (\d+) (-?\d+) (-?\d+) (\d+) ([01]) (\d+) (\d+) ([0-9A-F]+) ([0-9A-F]{8})(?=\s|$)")
STATUS = re.compile(rb"RAWSTAT on=(\d+) queued=(\d+) a1_seq=(\d+) a1_drop=(\d+) a2_seq=(\d+) a2_drop=(\d+)")


def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def decode_record(line):
    match = RECORD.search(ANSI.sub(b"", line))
    if not match:
        raise ValueError("malformed RAW1 record")
    body = match.group(0).rsplit(b" ", 1)[0]
    if fnv(body) != int(match[10], 16):
        raise ValueError("RAW1 checksum mismatch")
    ant, seq, rx, pps, edges, locked, dropped, n = map(int, match.groups()[:8])
    data = bytes.fromhex(match[9].decode("ascii"))
    if ant not in (1, 2) or not 1 <= n <= 512 or len(data) != n:
        raise ValueError("invalid RAW1 antenna/length")
    return dict(ant=ant, seq=seq, rx_us=rx, pps_us=pps, pps_edges=edges,
                pps_locked=bool(locked), device_dropped_chunks=dropped), data


class Framer:
    """Independent framing/checksum check; makes NO raw-field assumptions.

    A capture may begin/end mid-frame. Prefix discard or an incomplete final
    frame alone is not a receiver failure. A recorded gap resets framing.
    """
    def __init__(self):
        self.buf = bytearray()
        self.base = 0
        self.counts = collections.Counter()
        self.bad_checksum = self.bad_length = self.discarded = 0

    def feed(self, data, offset, gap=False):
        if gap:
            self.buf.clear()
        if not self.buf:
            self.base = offset
        self.buf.extend(data)
        frames = []
        while len(self.buf) >= 2:
            pos = self.buf.find(b"\xf1\xd9")
            if pos < 0:
                pos = len(self.buf) - int(self.buf[-1] == 0xF1)
            if pos:
                del self.buf[:pos]
                self.base += pos
                self.discarded += pos
            if len(self.buf) < 6:
                break
            size = int.from_bytes(self.buf[4:6], "little")
            if size > 8192:  # analysis guard only; all UART bytes remain in .bin
                self.bad_length += 1
                del self.buf[0]
                self.base += 1
                continue
            total = size + 8
            if len(self.buf) < total:
                break
            a = b = 0
            for value in self.buf[2:6+size]:
                a = (a + value) & 255
                b = (b + a) & 255
            if bytes((a, b)) != self.buf[6+size:total]:
                self.bad_checksum += 1
                del self.buf[0]
                self.base += 1
                continue
            kind = f"{self.buf[2]:02X}/{self.buf[3]:02X}"
            self.counts[kind] += 1
            frames.append(dict(kind=kind, payload_length=size, bin_offset=self.base,
                               payload_head_hex=self.buf[6:min(38, 6+size)].hex()))
            del self.buf[:total]
            self.base += total
        return frames


class Recorder:
    def __init__(self, folder):
        self.folder = folder
        self.bins = {a: (folder / f"ant{a}.bin").open("wb") for a in (1, 2)}
        self.index = (folder / "chunks.jsonl").open("w", encoding="utf-8")
        self.frames = (folder / "frames.jsonl").open("w", encoding="utf-8")
        self.framers = {a: Framer() for a in (1, 2)}
        self.stats = {a: dict(chunks=0, bytes=0, last_seq=0, missing_chunks=0,
                             device_dropped_chunks=0, first_rx_us=None, last_rx_us=None,
                             sequence_errors=0) for a in (1, 2)}
        self.invalid_records = 0
        self.last_status = None
        self.status_seen = False
        self.start_confirmed = False
        self.ended_early = False
        self.buffer = bytearray()

    def feed(self, data):
        self.buffer.extend(data)
        while b"\n" in self.buffer:
            line, _, self.buffer = self.buffer.partition(b"\n")
            clean = ANSI.sub(b"", line)
            status = STATUS.search(clean)
            if status:
                v = list(map(int, status.groups()))
                self.last_status = dict(on=v[0], queued=v[1], a1_seq=v[2], a1_drop=v[3],
                                        a2_seq=v[4], a2_drop=v[5])
                self.status_seen = True
                if self.start_confirmed and v[0] == 1 and v[2] == v[4] == 0:
                    # A fresh session after a board reset cannot be appended.
                    if any(s["chunks"] for s in self.stats.values()):
                        self.ended_early = True
                if v[0]:
                    self.start_confirmed = True
            if b"RAW1 " not in clean:
                continue
            try:
                r, payload = decode_record(clean)
            except ValueError:
                self.invalid_records += 1
                continue
            ant = r["ant"]
            s = self.stats[ant]
            gap = r["seq"] != s["last_seq"] + 1
            if r["seq"] <= s["last_seq"]:
                s["sequence_errors"] += 1
            else:
                s["missing_chunks"] += r["seq"] - s["last_seq"] - 1
            r["bin_offset"] = s["bytes"]
            r["length"] = len(payload)
            r["gap_before"] = gap
            self.bins[ant].write(payload)
            self.index.write(json.dumps(r) + "\n")
            for frame in self.framers[ant].feed(payload, s["bytes"], gap):
                frame.update(ant=ant, chunk_seq=r["seq"], read_end_us=r["rx_us"])
                self.frames.write(json.dumps(frame) + "\n")
            s["chunks"] += 1
            s["bytes"] += len(payload)
            s["last_seq"] = r["seq"]
            s["device_dropped_chunks"] = max(s["device_dropped_chunks"], r["device_dropped_chunks"])
            if s["first_rx_us"] is None:
                s["first_rx_us"] = r["rx_us"]
            s["last_rx_us"] = r["rx_us"]

    def finish(self, error=None):
        # A missing final newline indicates a partial console record.
        if b"RAW1 " in self.buffer:
            self.invalid_records += 1
        for f in [*self.bins.values(), self.index, self.frames]:
            f.close()
        problems = []
        if error:
            problems.append(error)
        if not self.start_confirmed:
            problems.append("capture start was not confirmed")
        if self.ended_early:
            problems.append("device capture expired or restarted during recording")
        end = self.last_status
        if not end or end["on"] or end["queued"]:
            problems.append("capture stop and complete queue drain were not confirmed")
        if self.invalid_records:
            problems.append(f"{self.invalid_records} invalid console records")
        for a, s in self.stats.items():
            f = self.framers[a]
            s.update(valid_frames=dict(f.counts), bad_frame_checksums=f.bad_checksum,
                     rejected_frame_lengths=f.bad_length, nonframe_or_resync_bytes=f.discarded,
                     trailing_unframed_bytes=len(f.buf))
            if end:
                s["final_device_seq"] = end[f"a{a}_seq"]
                s["device_dropped_chunks"] = max(s["device_dropped_chunks"], end[f"a{a}_drop"])
                s["unreceived_tail_chunks"] = max(0, end[f"a{a}_seq"] - s["last_seq"])
                if end[f"a{a}_seq"] != s["chunks"]:
                    problems.append(f"ant{a}: device/PC chunk totals differ")
            if s["missing_chunks"] or s["device_dropped_chunks"] or s["sequence_errors"]:
                problems.append(f"ant{a}: capture has gaps/drops/sequence errors")
            if not s["chunks"] or not f.counts.get("02/57"):
                problems.append(f"ant{a}: no valid raw-observation frames")
        report = dict(capture_integrity_ok=not problems, problems=problems,
                      invalid_console_records=self.invalid_records, final_device_status=end,
                      antennas=self.stats,
                      caveat="UART read/PPS snapshots are NOT GNSS measurement timestamps. "
                             "Integrity checks do not validate carrier fields or heading.")
        (self.folder / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        lines = ["Codex GNSS capture report", f"Capture integrity: {'PASS' if not problems else 'INCOMPLETE'}"]
        for a, s in self.stats.items():
            lines.append(f"ANT{a}: {s['bytes']} bytes, {s['chunks']} chunks, "
                         f"02/57={s['valid_frames'].get('02/57', 0)}, "
                         f"frame checksum errors={s['bad_frame_checksums']}, "
                         f"capture drops={s['device_dropped_chunks']}")
        lines += problems + [report["caveat"]]
        (self.folder / "summary.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        print("\n".join(lines), flush=True)
        return report


def record(args, folder):
    import serial
    recorder = Recorder(folder)
    transcript = (folder / "console.bin").open("wb")
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = args.port, 115200, 0.1
    s.write_timeout = 3
    s.dtr = s.rts = False  # opening must not reset the board
    error = None
    quiet_requested = False

    def request(commands, timeout=5):
        text = "".join(c + "\r" for c in commands).encode("ascii")
        s.write(text)
        response = bytearray()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            data = s.read(min(s.in_waiting or 1, 32768))
            if data:
                transcript.write(data)
                recorder.feed(data)
                response.extend(data)
                if response.count(b"HC> ") >= len(commands):
                    return bytes(response)
        raise TimeoutError(f"console response timed out: {commands[0]}")

    try:
        s.open()
        # Drain previous logs/prompts BEFORE counting command responses.
        settle = time.monotonic() + 0.5
        while time.monotonic() < settle:
            # Exclude stale prompts/records from BOTH recording and replay.
            s.read(min(s.in_waiting or 1, 32768))
        request(["RAWLOG OFF"])
        # Codex 2026-12-05: reduce USB log traffic for raw-data capture.
        if args.quiet:
            quiet_requested = True
            if b"OK log level = warn" not in request(["LOG LEVEL=warn"]):
                raise RuntimeError("could not set console log level to warn")
        # Only non-secret metadata. CFG may contain personal network names.
        request(["ID", "GET L", "GET MRP", "GET MRR"])
        response = request(["RAWLOG ON"])
        if b"RAWSTAT on=1" not in response:
            raise RuntimeError("firmware lacks RAWLOG support or could not start capture")
        started = time.monotonic()
        next_report = started + 10
        while time.monotonic() - started < args.seconds:
            # Codex 2026-12-05: one console round trip per queue drain.
            response = request(["RAWLOG BATCH"])
            if b"ERR RAWLOG" in response:
                raise RuntimeError("firmware lacks RAWLOG BATCH support")
            if b"RAWEMPTY" in response:
                time.sleep(0.015)
            if time.monotonic() >= next_report:
                status_reply = request(["RAWLOG STATUS"])
                if b"RAWSTAT on=1" not in status_reply:
                    recorder.ended_early = True
                    raise RuntimeError("device stopped capture before requested duration")
                print(f"{int(time.monotonic()-started)}s: " + " | ".join(
                    f"ANT{a} {v['bytes']} B, missing={v['missing_chunks']}, drops={v['device_dropped_chunks']}"
                    for a, v in recorder.stats.items()), flush=True)
                transcript.flush()
                next_report += 10
    except KeyboardInterrupt:
        print("Stopping and draining capture...", flush=True)
    except Exception as exc:
        error = str(exc)
    finally:
        if s.is_open:
            try:
                request(["RAWLOG OFF"])
                # No new chunks after OFF; at most 32 queued.
                for _ in range(2):
                    response = request(["RAWLOG BATCH"])
                    if b"RAWEMPTY" in response:
                        break
                request(["RAWLOG STATUS"])
            except Exception as exc:
                error = (error + "; " if error else "") + f"stop/drain: {exc}"
            if quiet_requested:
                try:
                    request(["LOG LEVEL=info"])
                except Exception as exc:
                    print(f"Could not restore info logging: {exc}", flush=True)
            s.close()
        transcript.close()
    return recorder.finish(error)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", default="COM6")
    p.add_argument("--seconds", type=int, default=1200)
    p.add_argument("--label", default="static")
    p.add_argument("--quiet", action="store_true",
                   help="keep warnings/errors during capture, then restore info logging")
    p.add_argument("--out", type=Path)
    p.add_argument("--replay", type=Path)
    args = p.parse_args()
    if args.replay:
        # Never overwrite original .bin/index/evidence on replay.
        folder = args.replay / ("replay_" + str(time.time_ns()))
        folder.mkdir()
        recorder = Recorder(folder)
        with (args.replay / "console.bin").open("rb") as f:
            while data := f.read(65536):
                recorder.feed(data)
        report = recorder.finish()
    else:
        if not 1 <= args.seconds <= 86400:
            p.error("--seconds must be 1..86400")
        label = re.sub(r"[^\w-]", "_", args.label)[:60]
        stamp = dt.datetime.now(dt.timezone(dt.timedelta(hours=8))).strftime("%Y%m%d_%H%M%S")
        folder = args.out or Path(__file__).resolve().parents[1] / "captures" / f"{stamp}_{label}"
        folder.mkdir(parents=True, exist_ok=False)
        (folder / "session.json").write_text(json.dumps(dict(
            created_utc=dt.datetime.now(dt.timezone.utc).isoformat(), label=args.label,
            port=args.port, requested_seconds=args.seconds, quiet=args.quiet, author="Codex 2026-12-05",
            timestamp_meaning="ESP UART read completion; PPS snapshot is not proof of sampling instant",
            antenna_geometry="Record actual centre spacing, orientation and movement separately"),
            indent=2), encoding="utf-8")
        print(f"Saving to {folder}", flush=True)
        report = record(args, folder)
    print(f"Files: {folder}", flush=True)
    return 0 if report["capture_integrity_ok"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
