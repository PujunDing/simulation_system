"""Compile shared libraries against the installed INET and OMNeT++ Release ABI."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from models.network.run import APP_DIRS, CORE, build_module

if __name__ == "__main__":
    for folder in [CORE, *APP_DIRS]:
        library = build_module(folder)
        if library:
            print(library)
