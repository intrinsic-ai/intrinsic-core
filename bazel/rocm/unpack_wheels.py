# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Unpacks wheels into one deterministic tar layer under a site-packages dir."""

import argparse
import io
import stat
import tarfile
import zipfile

_MTIME = 0


def main() -> None:
  parser = argparse.ArgumentParser()
  parser.add_argument("--out", required=True)
  parser.add_argument("--prefix", required=True, help="e.g. opt/amd/site-packages")
  parser.add_argument("wheels", nargs="+")
  args = parser.parse_args()
  seen_dirs: set[str] = set()
  with tarfile.open(args.out, "w") as tar:

    def add_dir(path: str) -> None:
      if not path or path in seen_dirs:
        return
      add_dir(path.rpartition("/")[0])
      seen_dirs.add(path)
      info = tarfile.TarInfo(path)
      info.type = tarfile.DIRTYPE
      info.mode = 0o755
      info.mtime = _MTIME
      tar.addfile(info)

    for wheel in sorted(args.wheels):
      with zipfile.ZipFile(wheel) as zf:
        for entry in sorted(zf.infolist(), key=lambda e: e.filename):
          if entry.is_dir():
            continue
          # Wheels may carry data outside purelib (the .data directory); the
          # ROCm wheels do not, and site-packages is all the images need.
          path = f"{args.prefix}/{entry.filename}"
          add_dir(path.rpartition("/")[0])
          data = zf.read(entry)
          info = tarfile.TarInfo(path)
          info.size = len(data)
          info.mtime = _MTIME
          unix_mode = (entry.external_attr >> 16) & 0o777
          info.mode = unix_mode or (0o755 if path.endswith((".so", "/bin")) else 0o644)
          if unix_mode & stat.S_IXUSR:
            info.mode |= 0o111
          tar.addfile(info, io.BytesIO(data))


if __name__ == "__main__":
  main()
