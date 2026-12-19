#!/usr/bin/env python3
"""Build the standalone Windows launcher, the RecompLauncher ZIP and the Linux archive from committed source.

  python release/package.py --fetch-windows-tools     a release (dist/<version>-<digest>)
  python release/package.py --write-manifest          after a change to the source: recomplauncher.json's installation

The shared launcher's packager, src/recomp-launcher/tools/recomp_package.py, with this game's profile (--help lists all).
The source the game is built from is release/source_bundle.py's source.zip."""
from shared_launcher import adopt

adopt(__name__, "recomp_package")
