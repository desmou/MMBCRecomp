"""Check a release folder before it is published: python release/check_release.py dist/<release folder> [--live].

The shared launcher's src/recomp-launcher/tools/recomp_release_check.py with this game's profile (--help lists all)."""
from shared_launcher import adopt

adopt(__name__, "recomp_release_check")
