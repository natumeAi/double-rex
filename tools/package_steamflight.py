"""Package only the production bridge and the self-contained UE4SS mod."""
from pathlib import Path
import hashlib
import json
import mmap
import sys
from zipfile import ZipFile, ZIP_DEFLATED
from inspect_build import PE
from package_probe import package_probe

ROOT=Path(__file__).resolve().parents[1]
dll=ROOT/"native/build/AC8SteamBridge.dll"
with dll.open("rb") as stream, mmap.mmap(stream.fileno(),0,access=mmap.ACCESS_READ) as data:
    pe=PE(data)
    assert pe.machine==0x8664,"expected Win64 bridge"
    names=pe.exports()
    assert names=={"Ac8SteamStart"},f"unexpected production DLL exports: {names}"

files={
    "enabled.txt":ROOT/"ue4ss/AC8CoopFlightLab/enabled.txt",
    "README.zh-CN.md":ROOT/"steamflight/README.zh-CN.md",
    "LICENSE":ROOT.parent/"LICENSE",
    "Scripts/main.lua":ROOT/"steamflight/main.lua",
    "Scripts/wire.lua":ROOT/"steamflight/wire.lua",
    "Scripts/coop.lua":ROOT/"steamflight/coop.lua",
    "Scripts/sortie.lua":ROOT/"steamflight/sortie.lua",
    "Scripts/hangar.lua":ROOT/"steamflight/hangar.lua",
    "Scripts/hud.lua":ROOT/"steamflight/hud.lua",
    "Scripts/history.lua":ROOT/"ue4ss/AC8CoopFlightLab/Scripts/history.lua",
    "Scripts/proxy.lua":ROOT/"ue4ss/AC8CoopFlightLab/Scripts/proxy.lua",
    "Scripts/AC8SteamBridge.dll":dll,
}
manifest={"name":"AC8 Steam Flight","version":"0.5.0","wire_protocol":3,"lobby_version":"3.0",
          "validation":"Offline tests for roster, callsigns, HUD, radar and sortie handshake. Two-PC in-game verification pending.",
          "sha256":{name:hashlib.sha256(path.read_bytes()).hexdigest() for name,path in files.items()}}
destination=ROOT/"dist/AC8CoopSteamFlight-v0.5.0.zip"
destination.parent.mkdir(parents=True,exist_ok=True)
with ZipFile(destination,"w",ZIP_DEFLATED) as archive:
    for name,path in files.items():archive.write(path,"AC8CoopFlightLab/"+name)
    archive.writestr("AC8CoopFlightLab/manifest.json",json.dumps(manifest,ensure_ascii=False,indent=2)+"\n")
with ZipFile(destination) as archive:
    assert archive.testzip() is None
    assert not any("steam_api64.dll" in name or ".test.dll" in name for name in archive.namelist())
    for name,digest in manifest["sha256"].items():
        assert hashlib.sha256(archive.read("AC8CoopFlightLab/"+name)).hexdigest()==digest
print(destination)
print(f"{destination.stat().st_size} bytes; production DLL exports and all packaged hashes verified")

if "--flight-only" not in sys.argv:
    package_probe()
