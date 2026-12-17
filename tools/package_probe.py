"""Build the read-only probe without rebuilding the Steam bridge."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]


def package_probe():
    probe = ROOT / "ue4ss/AC8CoopProbe"
    destination = ROOT / "dist/AC8CoopProbe-v4.1.zip"
    destination.parent.mkdir(parents=True, exist_ok=True)
    names = ("enabled.txt", "README.zh-CN.md", "Scripts/main.lua")
    with ZipFile(destination, "w", ZIP_DEFLATED) as archive:
        for name in names:
            archive.write(probe/name, "AC8CoopProbe/"+name)
    with ZipFile(destination) as archive:
        assert archive.testzip() is None
        assert archive.namelist() == ["AC8CoopProbe/"+name for name in names]
        for file in archive.namelist():
            assert archive.read(file) == (ROOT/"ue4ss"/file).read_bytes()
    print(destination)


if __name__ == "__main__":
    package_probe()
