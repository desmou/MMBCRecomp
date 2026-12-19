"""Verify the Windows updater SDK and sign a release's update feed: python release/update_tools.py [sign DIST].

The shared launcher's src/recomp-launcher/tools/recomp_updates.py with this game's profile (--help lists all)."""
from shared_launcher import adopt

adopt(__name__, "recomp_updates")
