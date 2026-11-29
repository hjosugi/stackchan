"""Build the Pages site and its offline ZIP from docs and the public CI images."""
import hashlib
from pathlib import Path
import re
import shutil
import sys
from zipfile import ZIP_DEFLATED, ZipFile

import markdown

root = Path(__file__).resolve().parents[1]
images, site = map(Path, sys.argv[1:])
docs = root / "docs"
public_images = ["StackchanVoice.ino.bin", "StackchanVoice.ino.merged.bin", "desk.xsa"]
checksums = "".join(f"{hashlib.sha256((images / name).read_bytes()).hexdigest()}  {name}\n" for name in public_images)
if (images / "SHA256SUMS").read_text() != checksums or not re.fullmatch(r"[0-9a-f]{40}\n", (images / "commit.txt").read_text()):
    raise ValueError("image checksums or source revision do not match the CI manifest")

site.mkdir(parents=True, exist_ok=False)
(site / "downloads").mkdir()
for name in [*public_images, "SHA256SUMS", "commit.txt"]:
    shutil.copyfile(images / name, site / "downloads" / name)
for name in ["README.md", "personal-firmware.md", "awesome-stack-chan.md", "subtitle-preview.png", "firmware-notices.txt"]:
    shutil.copyfile(docs / name, site / name)
shutil.copyfile(root / "LICENSE", site / "LICENSE")

index = (docs / "index.html").read_text()
marker = "<!-- awesome-catalog -->"
if index.count(marker) != 1:
    raise ValueError("expected one community catalogue in the report")
catalogue = (docs / "awesome-stack-chan.md").read_text()
sections = catalogue[catalogue.index("## "):].replace("## ", "### ")
table = markdown.markdown(sections, extensions=["tables"])
index = index.replace(marker, "<details><summary>全41件の用途と対象機種を開く</summary>\n" + table + "\n</details>")
(site / "index.html").write_text(index)

with ZipFile(site.parent / "stackchan-public.zip", "w", compression=ZIP_DEFLATED) as archive:
    for file in sorted(site.rglob("*")):
        if file.is_file():
            archive.write(file, file.relative_to(site))
