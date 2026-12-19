"""The shared launcher's checks of this game (src/recomp-launcher/tools/recomp_game_checks.py): its copy of the launcher,
its profile, recomplauncher.json, what the packages carry, the release check and the update feed."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "release"))
import package  # noqa: E402,F401  (the shared packager with this game's profile)
from recomp_game_checks import *  # noqa: E402,F401,F403

if __name__ == "__main__":
    unittest.main()
