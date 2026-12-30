# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Add the GitHub-built diagnostic helpers to the immutable bundle identity."""
import hashlib
import json
import os
from pathlib import Path

from common import verify_files

if os.environ.get("GITHUB_ACTIONS") != "true":
    raise SystemExit("Seal only in GitHub Actions")
root = Path.cwd()
path = root / "diagnosis/manifest.json"
manifest = json.loads(path.read_text())
for file in sorted((root / "diagnosis").rglob("*")):
    if file.is_file() and file != path:
        manifest["sha256"][str(file.relative_to(root))] = hashlib.sha256(file.read_bytes()).hexdigest()
path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
verify_files(root)
print("Sealed diagnostic sources, helpers, libraries and unchanged fixed runtime")
