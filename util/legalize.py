"""Conflict repair and fixed-row/order placement using the adopted LEMON backend."""
import json
import time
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
        PARAMETERS["congestion"], PARAMETERS["activation"], 8, PARAMETERS["anchor"]]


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
    np.save(predictions / "flip_y.npy", design["template_flip_y"].astype(np.int32))
    output = working_directory / "placement.npy"
    from util.repair_tail import propose_batch
    args = legalizer_arguments(design, working_directory, output)
    args[8] = 7  # one CPU is reserved for the parent's independent batch
    n = len(design["arrays"]["cell_xy"])

    def on_channels(stream):
        data = stream.read(n * 4)
        if len(data) != n * 4:
            return  # let run_native report the solver failure
        start = time.perf_counter()
        propose_batch(design, candidates, np.frombuffer(data, dtype=np.int32))
        design["batch_seconds"] = time.perf_counter() - start

    detail = run_native("legalize", args, on_channels)
    design["backend_statistics"] = json.loads(detail)
    return np.load(output, allow_pickle=False)
