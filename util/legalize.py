"""Conflict repair and fixed-row/order placement using the adopted LEMON backend."""
import json
import numpy as np
from util.native_tools import PARAMETERS, run_native


def legalizer_arguments(design, working_directory, output_file):
    """Return the same ordered arguments for initial placement and tail replay.

    design contains parsed arrays and its compact directory; output_file is the
    native int32[N,4] placement file. The caller appends a seed for replay mode.
    """
    count = len(design["arrays"]["cell_xy"])
    return [design["compact_directory"], working_directory / "predictions", output_file,
        int(count * PARAMETERS["event_fraction"]), PARAMETERS["edge"], PARAMETERS["distance"],
        PARAMETERS["congestion"], PARAMETERS["activation"], PARAMETERS["eviction"],
        PARAMETERS["eviction_count"], 8, PARAMETERS["anchor"], 1]


def legalize(design, candidates, working_directory):
    """Map candidates[N,16] to int32[N,4] site/row/channel/rank placements.

    This stage preserves shared-row geometric constraints. Local whole-cell
    choices, source compression and generic reinsertion precede LEMON placement.
    """
    predictions = working_directory / "predictions"
    predictions.mkdir()
    np.save(predictions / "ids.npy", candidates["channel_ids"])
    np.save(predictions / "score_loss.npy", candidates["score_losses"])
    np.save(predictions / "channel_table.npy", candidates["channel_table"])
    output = working_directory / "placement.npy"
    detail = run_native("legalize", legalizer_arguments(design, working_directory, output))
    design["backend_statistics"] = json.loads(detail)
    return np.load(output, allow_pickle=False)
