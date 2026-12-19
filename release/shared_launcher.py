"""The release scripts in this folder are the shared launcher's tools (src/recomp-launcher/tools, see
src/recomp-launcher.txt) with this game's profile, release/game.json: each one runs, or imports as, the tool it names."""
import importlib
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "src/recomp-launcher/tools"


def adopt(name, tool):
    """Run the tool (the script was started) or stand for it (the script was imported under name)."""
    if str(TOOLS) not in sys.path:
        sys.path.insert(0, str(TOOLS))
    import recomp_profile
    recomp_profile.use(ROOT)
    module = importlib.import_module(tool)
    if name == "__main__":
        module.run()
    else:
        sys.modules[name] = module
