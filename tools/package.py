"""Package only the executable, configuration and CA roots; never cache files or local tokens."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

root = Path(__file__).resolve().parent.parent
files = [root / "dist/PocketDash.app", root / "dist/pocketdash/config.json", root / "dist/pocketdash/cacert.pem"]
for file in files:
    if not file.is_file():
        raise SystemExit(f"Missing required bundle file: {file.name}")
if files[1].read_bytes() != (root / "config/config.example.json").read_bytes():
    raise SystemExit("Refusing to package a customized config.json")
with ZipFile(root / "dist/PocketDash-626.zip", "w", ZIP_DEFLATED) as archive:
    for file in files:
        archive.write(file, "applications/" + file.relative_to(root / "dist").as_posix())
print("Created dist/PocketDash-626.zip")
