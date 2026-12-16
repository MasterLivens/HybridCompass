"""
TAU1201 (Allystar HD8040D) Live Dual-Frequency (L1 + L5/B2a) Carrier-Phase & Pseudorange Monitor
Verified on COM5 @ 115200 bps (Firmware: 3.1509.dcaae6 / HD8040D.00523ee4).

Usage:
    python hardware/scripts/tau1201_phase_monitor.py COM5
"""
import ctypes
from ctypes import wintypes
import struct, sys, time

GENERIC_READ  = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

SIG_NAMES = {
    0x0002: "GPS-L1CA",
    0x0402: "GPS-L5",
    0x0004: "QZS-L1CA",
    0x0404: "QZS-L5",
    0x0005: "QZS-L1S",
    0x0405: "QZS-L5S",
    0x0009: "SBAS-L1",
    0x0010: "GAL-E1",
    0x0410: "GAL-E5a",
    0x0020: "BDS-B1I",
    0x0021: "BDS-B1I(GEO)",
    0x0420: "BDS-B2a(L5)",
}

class DCB(ctypes.Structure):
    _fields_ = [
        ("DCBlength", wintypes.DWORD), ("BaudRate", wintypes.DWORD), ("fBitFields", wintypes.DWORD),
        ("wReserved", wintypes.WORD), ("XonLim", wintypes.WORD), ("XoffLim", wintypes.WORD),
        ("ByteSize", wintypes.BYTE), ("Parity", wintypes.BYTE), ("StopBits", wintypes.BYTE),
        ("XonChar", ctypes.c_char), ("XoffChar", ctypes.c_char), ("ErrorChar", ctypes.c_char),
        ("EofChar", ctypes.c_char), ("EvtChar", ctypes.c_char), ("wReserved1", wintypes.WORD),
    ]

class COMMTIMEOUTS(ctypes.Structure):
    _fields_ = [
        ("ReadIntervalTimeout", wintypes.DWORD), ("ReadTotalTimeoutMultiplier", wintypes.DWORD),
        ("ReadTotalTimeoutConstant", wintypes.DWORD), ("WriteTotalTimeoutMultiplier", wintypes.DWORD),
        ("WriteTotalTimeoutConstant", wintypes.DWORD),
    ]

def open_serial(port="COM5", baud=115200):
    h = kernel32.CreateFileW(f"\\\\.\\{port}", GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None)
    if h == wintypes.HANDLE(-1).value or h == -1:
        raise OSError(f"Cannot open {port} (WinError {ctypes.get_last_error()})")
    dcb = DCB()
    dcb.DCBlength = ctypes.sizeof(DCB)
    kernel32.GetCommState(h, ctypes.byref(dcb))
    dcb.BaudRate = baud; dcb.ByteSize = 8; dcb.Parity = 0; dcb.StopBits = 0; dcb.fBitFields = 1
    kernel32.SetCommState(h, ctypes.byref(dcb))
    kernel32.SetCommTimeouts(h, ctypes.byref(COMMTIMEOUTS(10, 0, 40, 0, 100)))
    kernel32.PurgeComm(h, 0x000F)
    return h

def hd_pkt(cls_id, msg_id, payload=b""):
    body = bytes([cls_id, msg_id]) + len(payload).to_bytes(2, "little") + payload
    ck_a = ck_b = 0
    for b in body:
        ck_a = (ck_a + b) & 0xFF
        ck_b = (ck_b + ck_a) & 0xFF
    return b"\xF1\xD9" + body + bytes([ck_a, ck_b])

def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM5"
    h = open_serial(port, 115200)
    nw = wintypes.DWORD()
    nr = wintypes.DWORD()
    chunk = ctypes.create_string_buffer(4096)

    try:
        # 1. Enable HD8040D Baseband Raw Tracking Stream: F1 D9 02 01 01 00 01 05 12
        kernel32.WriteFile(h, hd_pkt(0x02, 0x01, b"\x01"), 9, ctypes.byref(nw), None)
        # 2. Enable 1Hz NAV-SVINFO (0x01 0x30) for full Pseudorange + Azimuth/Elevation
        kernel32.WriteFile(h, hd_pkt(0x06, 0x01, bytes([0x01, 0x30, 0x01])), 11, ctypes.byref(nw), None)
        print(f"Listening on {port} @ 115200 bps (Press Ctrl+C to stop)...")

        buf = bytearray()
        sv_meta = {}  # svid -> (el, az, pseudorange_m)
        while True:
            ok = kernel32.ReadFile(h, chunk, 4096, ctypes.byref(nr), None)
            if ok and nr.value > 0:
                buf.extend(chunk.raw[:nr.value])
            else:
                time.sleep(0.01)
                continue

            while True:
                idx = buf.find(b"\xF1\xD9")
                if idx < 0 or len(buf) - idx < 8:
                    if idx > 0:
                        del buf[:idx]
                    break
                plen = int.from_bytes(buf[idx+4:idx+6], "little")
                if plen > 4096:
                    del buf[:idx+2]
                    continue
                if len(buf) - idx < 8 + plen:
                    if idx > 0:
                        del buf[:idx]
                    break
                body = buf[idx+2:idx+6+plen]
                ca = cb = 0
                for b in body:
                    ca = (ca + b) & 0xFF; cb = (cb + ca) & 0xFF
                if buf[idx+6+plen] != ca or buf[idx+7+plen] != cb:
                    del buf[:idx+2]
                    continue

                cls_id, msg_id = buf[idx+2], buf[idx+3]
                pay = bytes(buf[idx+6:idx+6+plen])
                del buf[:idx+8+plen]

                if cls_id == 0x01 and msg_id == 0x30 and len(pay) >= 8:
                    itow, nch = struct.unpack_from("<II", pay, 0)
                    for k in range(nch):
                        r = pay[8+k*24 : 8+(k+1)*24]
                        svid, _, _, cno, el, az, _, _, pr_m = struct.unpack("<HBBBbhifd", r)
                        sv_meta[svid] = (el, az, pr_m)

                elif cls_id == 0x02 and msg_id == 0x57 and len(pay) >= 260:
                    t_epoch = struct.unpack_from("<d", pay, 0)[0]
                    t_rx    = struct.unpack_from("<d", pay, 16)[0]
                    nrec    = (len(pay) - 260) // 48
                    print(f"\n=== Epoch {t_epoch:.3f}s (RxClk={t_rx:.6f}s, Channels={nrec}) ===")
                    print(f"{'Signal':13s} {'PRN':>4s} {'SNR':>4s} {'Lock':>4s} {'CarrFrac(cyc)':>14s} {'CodeFrac':>10s} {'CarrNCO(Hz)':>13s} {'Pseudorange(m)':>15s}")
                    for k in range(nrec):
                        rec = pay[260+k*48 : 260+(k+1)*48]
                        sv, sig, _, _, code_f, carr_f, nco_c, _ = struct.unpack_from("<HHhhffdd", rec, 0)
                        _, lock_s, h46 = struct.unpack_from("<BBH", rec, 44)
                        snr = h46 & 0xFF
                        sname = SIG_NAMES.get(sig, f"0x{sig:04X}")
                        meta_key = (200 + sv) if (sig & 0x00F0) == 0x0020 else sv
                        _, _, pr_m = sv_meta.get(meta_key, (0, 0, 0.0))
                        print(f"{sname:13s} {sv:4d} {snr:4d} {lock_s:4d} {carr_f:14.6f} {code_f:10.6f} {nco_c:13.4f} {pr_m:15.3f}")
    except KeyboardInterrupt:
        print("\nStopping raw stream...")
        kernel32.WriteFile(h, hd_pkt(0x02, 0x01, b"\x00"), 9, ctypes.byref(nw), None)
        kernel32.WriteFile(h, hd_pkt(0x06, 0x01, bytes([0x01, 0x30, 0x00])), 11, ctypes.byref(nw), None)
    finally:
        kernel32.CloseHandle(h)

if __name__ == "__main__":
    main()
