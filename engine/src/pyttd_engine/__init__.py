"""OpenTTD built as a Python extension module, with the data files it needs

low level: use the pyttd package. One engine runs per process
"""

from importlib.metadata import distributions
from pathlib import Path

from . import _openttd

__all__ = ["BINARY_PATH", "DATA_DIR", "OPENTTD_VERSION", "__version__", "_openttd"]

# this package's own metadata, which may not be the pip-installed pyttd-engine: pyttd also loads engines of other OpenTTD versions from its cache (see pyttd.engines)
__version__ = next((d.version for d in distributions(path=[str(Path(__file__).resolve().parent.parent)]) if d.metadata["Name"] == "pyttd-engine"), "0+unknown")

#: OpenTTD release this engine is built from, e.g. "15.3"; servers must run the same one.
OPENTTD_VERSION: str = _openttd.OPENTTD_REVISION

#: Base set, language, AI/GS compat scripts and the PyAgent stub, laid out as OpenTTD expects next to its binary.
DATA_DIR = Path(__file__).resolve().parent / "data"

#: Passed as argv[0]; OpenTTD looks for its data files next to the binary.
BINARY_PATH = DATA_DIR / "openttd"
