"""Shared configuration and prebuilt native tools; no runtime compilation."""
import json
import os
from pathlib import Path
import subprocess

PROJECT_ROOT = Path(__file__).resolve().parent.parent
BIN_DIRECTORY = PROJECT_ROOT / "util/bin"
PARAMETERS = json.loads((PROJECT_ROOT / "config.json").read_text(encoding="utf-8"))


def run_native(name, arguments):
    """Run a prebuilt stage with scalar/file arguments and return its JSON text.

    Inputs are an executable name and its ordered argument list. Native solver
    failure is propagated to the caller; no external placement audit is run.
    """
    suffix = ".exe" if os.name == "nt" else ""
    command = [str(BIN_DIRECTORY / (name + suffix))]
    for value in arguments:
        command.append(str(value))
    environment = os.environ.copy()
    environment["MOVEMENT_EXCESS_WEIGHT"] = str(PARAMETERS["excess"])
    environment["LEGALIZER_FLOW_REDUCTION"] = "2"
    environment["LEGALIZER_WHOLE_ROUNDS"] = str(PARAMETERS["whole_rounds"])
    result = subprocess.run(command, env=environment, capture_output=True)
    if result.returncode:
        raise RuntimeError(result.stderr.decode("utf-8", errors="replace"))
    return result.stdout.decode("utf-8")
