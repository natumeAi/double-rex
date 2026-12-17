"""Read-only v0.3.2 flight diagnostics. Print one ID-free JSON record per sample."""
import argparse
from datetime import datetime
import json
from pathlib import Path
import struct
import time
import zlib


STATES = ("disabled", "waiting_for_room_peer", "waiting_for_peer", "build_mismatch",
          "mission_mismatch", "aircraft_mismatch", "peer_inactive", "waiting_for_ack",
          "connected", "steam_unavailable", "peer_timed_out", "invalid_peer_id", "steam_send_error")


def checked(data, size):
    if len(data) != size or zlib.crc32(data[:-4]) != struct.unpack_from("<I", data, size - 4)[0]:
        raise ValueError("partial or corrupt frame")
    return data[:-4]


def snapshot(root):
    status = root / "steam-status.txt"
    inbox = root / "remote.state"
    fields = dict(line.split("=", 1) for line in status.read_text(encoding="ascii").splitlines() if "=" in line)
    raw = inbox.read_bytes()
    if len(raw) not in (316, 332):
        raise ValueError("unsupported frame size")
    body = checked(raw, len(raw))
    now, state, seq, role, supply = struct.unpack_from("<QIQII", body)
    packet = checked(body[28:], len(raw)-32)
    magic, version, size, _, active, nonce, peer_seq, arrival, generation = struct.unpack_from("<8sIIIIQQQI", packet)
    if (magic != b"AC8FLY1\0" or (version, size) not in ((2, 284), (3, 300))
            or size != len(raw)-32 or state >= len(STATES) or role > 2 or supply > 4):
        raise ValueError("unsupported frame")
    if fields["Status"] != STATES[state] or bool(active) != (state == 8):
        raise ValueError("inconsistent states")
    if any(abs(time.time() - p.stat().st_mtime) > limit for p, limit in ((inbox, 2), (status, 3))):
        raise ValueError("stale files")
    result = {
        "observed_local": datetime.now().astimezone().isoformat(timespec="milliseconds"),
        "role": ("solo", "host", "guest")[role],
        "peer_present": int(fields["PeerSteamId64"]) != 0,
        "status": STATES[state],
        "sent": int(fields["PacketsSent"]), "received": int(fields["PacketsReceived"]),
        "send_result": int(fields["LastSteamSendResult"]),
        "local_sequence": seq,
        "supply": ("unknown", "outside", "waiting", "together", "host_ready")[supply],
    }
    if active:
        result.update(peer_sequence=peer_seq, arrival_age_ms=now - arrival)
        # Only report projections matching this exact inbox. Never export positions or nonces.
        try:
            points = checked((root / "markers.state").read_bytes(), 160)
            if struct.unpack_from("<QQI", points) == (seq, nonce, generation):
                projected = [x >= 0 and y >= 0 for x, y in struct.iter_unpack("<ii", points[20:])]
                result.update(peer_projected=projected[0], ai_projected=sum(projected[1:]))
        except (ValueError, OSError):
            pass  # Optional file, written independently of the inbox.
    return result


def sample(root):
    # The game rewrites files in place. Retry around truncation and transitions.
    for _ in range(5):
        try:
            return snapshot(root)
        except (KeyError, ValueError, OSError):
            time.sleep(.04)
    return {"observed_local": datetime.now().astimezone().isoformat(timespec="milliseconds"),
            "status": "sample_unavailable"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="AC8CoopFlightLab mod folder")
    parser.add_argument("--samples", type=int, default=2, help="number of samples, one per second")
    args = parser.parse_args()
    if args.samples < 1 or not args.root.is_dir():
        parser.error("provide a mod folder and a positive sample count")
    for index in range(args.samples):
        if index:
            time.sleep(1)
        print(json.dumps(sample(args.root)), flush=True)
