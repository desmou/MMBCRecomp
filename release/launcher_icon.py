"""The launcher's icon (release/game.json's art.icon) as a PNG file: python release/launcher_icon.py SIZE OUTPUT.png

The shared launcher's src/recomp-launcher/tools/recomp_icon.py with this game's profile."""
from shared_launcher import adopt

adopt(__name__, "recomp_icon")
