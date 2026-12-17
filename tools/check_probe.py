"""Check whether a captured probe log has usable schema and flight telemetry."""

import argparse
from collections import Counter
import json
import math
from pathlib import Path


def check(path):
    records = [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
    counts = Counter(record["event"] for record in records)
    schema_errors = [record for record in records if record["event"] == "read_error"
                     and record.get("field", "").endswith((":property", ":function"))]
    planes = [record for record in records if record["event"] == "sample"
              and (record.get("is_player_plane") is True or "/Player/Plane/" in record.get("class", ""))]
    required = [kind + "_" + axis for kind, axes in (
        ("position", ("X", "Y", "Z")), ("velocity", ("X", "Y", "Z")),
        ("rotation", ("Pitch", "Yaw", "Roll"))) for axis in axes]
    def finite(value):
        return type(value) in (int, float) and math.isfinite(value)
    incomplete = sum(any(not finite(record.get(key)) for key in required) for record in planes)
    core_classes = ("LivePlayerPlane", "LiveNetworkPlayerPlane", "LiveNetworkManager", "LiveNetworkCoopGameMode")
    summaries = {(record["owner"], record["kind"]) for record in records
                 if record["event"] == "schema_summary" and record.get("complete") is True}
    missing_summaries = [kind + "." + member for kind in core_classes for member in ("property", "function")
                         if ("Class /Script/Live." + kind, member) not in summaries]
    print("Events:", json.dumps(dict(counts), sort_keys=True))
    print(f"Schema enumeration errors: {len(schema_errors)}")
    print(f"Plane samples: {len(planes)}; incomplete pose: {incomplete}")
    print("Missing complete schema summaries:", ", ".join(missing_summaries) or "none")
    contexts = Counter(r.get("world", "<unknown>") for r in records if r["event"] == "context")
    print("Recorded world contexts:", dict(contexts))
    if not planes:
        if contexts and all("/Game/Maps/Menu/" in world for world in contexts):
            print("Menu worlds only. No flight observed during capture.")
        else:
            print("No local plane samples. Check world and controller state.")
        if any(r.get("reason") == "capture limit" for r in records if r["event"] == "end"):
            print("Legacy polling limit reached. Use v4 to wait for a local plane.")
    flight_ready = True
    if any(r.get("probe_version", 0) >= 3 for r in records if r["event"] == "begin"):
        usable = [r for r in planes if r.get("movement") is True and r.get("alive") is True
                  and r.get("hidden") is False and r.get("replay") is False and r.get("body_mesh") is True
                  and type(r.get("aircraft")) is int and r["aircraft"] >= 0
                  and "/Game/Maps/Ingame/Mission" in r.get("world", "")]
        flight_ready = bool(usable)
        actors = [r for r in records if r["event"] == "coop_actor"]
        print("Controllable flight samples with body mesh:", len(usable))
        if planes:
            print("Plane discovery paths:", dict(Counter(r.get("source","controller") for r in planes)))
            print("Unique wingman actors:", len({r["name"] for r in actors if r.get("wingman") is True}))
            print("Wingman list sizes:", sorted({r["count"] for r in records if r["event"]=="wingman_list"}))
            if any(r.get("field")=="wingman.list" for r in records if r["event"]=="read_error"):
                print("Wingman list incomplete. Counts above cover successful reads only.")
            slots = [r for r in records if r["event"]=="wingman_slot"]
            if slots:
                print("Unresolved wingman slots:", sum("plane" not in r for r in slots), "of", len(slots))
            wingmen = {r["name"]:r.get("role") for r in actors if r["kind"]=="LiveAIWingmanPlane"}
            print("Distinct wingmen by observed role:", dict(Counter(wingmen.values())))
            print("Projected AI samples:", sum(finite(r.get("screen_x")) and finite(r.get("screen_y")) for r in actors))
            pairs = Counter((r.get("overlap","unknown"),r.get("player_inside","unknown"))
                            for r in actors if r["kind"]=="LiveReturnVolume")
            print("Return volume (overlap, player in member list):", dict(pairs))
            states = Counter((r.get("tests_player"),r.get("player_inside")) for r in actors
                             if r["kind"]=="LiveReturnVolume" and r.get("enabled") is True)
            print("Enabled return volume (testing player, member):", dict(states))
        else:
            print("Wingmen, AI projection and return volumes: not measured.")
        print("Missing candidate classes:", [r["name"] for r in records if r["event"] == "missing_class"])
        print("Read errors:", sorted({r["field"] for r in records if r["event"] == "read_error"}))
    for record in schema_errors[:2]:
        print(record["field"] + ": " + record["message"].splitlines()[0])
    return flight_ready and bool(planes) and not schema_errors and not incomplete and not missing_summaries and not counts["fatal"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    raise SystemExit(0 if check(args.log) else 1)
