#!/usr/bin/env python3
"""Write an ignored build header from MINIMAX_API_KEY or a local dotenv file."""

import argparse
import json
import os
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--env-file", type=Path)
parser.add_argument("--region", choices=("cn", "intl"), default="intl")
args = parser.parse_args()
key = os.environ.get("MINIMAX_API_KEY", "")
if args.env_file:
    for line in args.env_file.read_text().splitlines():
        name, sep, value = line.partition("=")
        if sep and name.strip() == "MINIMAX_API_KEY":
            key = value.strip().strip("\"'")
            break
if not re.fullmatch(r"[A-Za-z0-9_.-]+", key):
    parser.error("A valid MINIMAX_API_KEY is required")

directory = Path(__file__).resolve().parents[1] / ".runtime"
if args.region == "cn":
    directory /= "cn"
directory.mkdir(mode=0o700, exist_ok=True)
path = directory / "minimax_private.h"
fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
with os.fdopen(fd, "w") as output:
    output.write("#define SAYCRAFT_MINIMAX_KEY " + json.dumps(key) + "\n")
print("Wrote the private demo build configuration.")
