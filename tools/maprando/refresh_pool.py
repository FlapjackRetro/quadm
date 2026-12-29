"""Generate the four requested layout batches in one GPU session."""
import json
import os
from pathlib import Path
import sys
import time

job = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(Path.cwd() / "python"))
if os.name == "nt" and os.environ.get("QUADM_MAP_GEN_DLL_DIR"):
    dll_dir = os.add_dll_directory(os.environ["QUADM_MAP_GEN_DLL_DIR"])

import serve


def main():
    config = serve.load_serving_config(job / "serving.json")
    state = serve.create_serving_state(config, serve.load_model_input(Path(sys.argv[2])), None, False)
    serve.initialize_serving_state(state)
    requests = json.loads((job / "requests.json").read_bytes())
    total = sum(request["max_num_maps"] for request in requests.values())
    completed = 0
    started = time.monotonic()
    for layout, request in requests.items():
        target = request["max_num_maps"]
        seen = set()
        responses = []
        empty_batches = 0
        while len(seen) < target:
            request["max_num_maps"] = target - len(seen)
            batch = serve.generate_response_data(state, serve.GenerateRequest(**request))
            # GPU batches can be empty or contain a previously accepted room arrangement.
            keep = []
            for i, ids in enumerate(batch["rooms"]["id"]):
                rooms = batch["rooms"]
                identity = tuple(sorted(zip(ids, rooms["x"][i], rooms["y"][i])))
                if identity not in seen:
                    seen.add(identity)
                    keep.append(i)
            if keep:
                responses.append({group: {key: [values[i] for i in keep] for key, values in batch[group].items()}
                                  for group in ("rooms", "edges")})
                completed += len(keep)
                empty_batches = 0
            else:
                empty_batches += 1
                if empty_batches >= 16:
                    raise RuntimeError(f"No usable {layout} maps after 16 consecutive batches")
            eta = "estimating time"
            if completed:
                remaining = (time.monotonic() - started) * (total - completed) / completed
                eta = "under 1 min left" if remaining < 60 else f"~{int(remaining + 59) // 60} min left"
            print(f"{layout}  {completed}/{total}  {eta}", flush=True)
        (job / f"{layout}.json").write_text(json.dumps(responses, separators=(",", ":")), encoding="utf-8")


if __name__ == "__main__":
    main()
