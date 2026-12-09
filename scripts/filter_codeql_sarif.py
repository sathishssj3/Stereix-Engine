"""Filter third-party FetchContent (_deps) alerts from CodeQL SARIF files."""

from __future__ import annotations

import json
import sys
from pathlib import Path


def _resolve_uri(art_loc: dict, artifacts: list) -> str:
    uri = art_loc.get("uri")
    if not uri and isinstance(art_loc.get("index"), int):
        idx = art_loc["index"]
        if 0 <= idx < len(artifacts):
            uri = artifacts[idx].get("location", {}).get("uri", "")
    normalized = (uri or "").replace("\\", "/")
    while normalized.startswith("./"):
        normalized = normalized[2:]
    return normalized


def _is_fetchcontent_dep(uri: str) -> bool:
    return (
        "/_deps/" in uri
        or uri.startswith("_deps/")
        or uri.startswith("build/_deps/")
    )


def filter_sarif_file(path: Path) -> tuple[int, int]:
    """Strip results whose locations are all inside _deps/. Returns (removed, kept)."""
    data = json.loads(path.read_text(encoding="utf-8"))
    removed = 0
    kept_total = 0

    for run in data.get("runs", []):
        artifacts = run.get("artifacts", [])
        kept = []
        for res in run.get("results", []):
            locs = res.get("locations", [])
            uris = [
                _resolve_uri(
                    loc.get("physicalLocation", {}).get("artifactLocation", {}),
                    artifacts,
                )
                for loc in locs
            ]
            if uris and all(u and _is_fetchcontent_dep(u) for u in uris):
                removed += 1
            else:
                kept.append(res)
        run["results"] = kept
        kept_total += len(kept)

    path.write_text(json.dumps(data), encoding="utf-8")
    return removed, kept_total


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("Usage: filter_codeql_sarif.py <sarif-dir-or-file>", file=sys.stderr)
        return 2

    target = Path(argv[1])
    if not target.exists():
        print(f"No SARIF output found at {target}; skipping filter.")
        return 0

    sarif_files = [target] if target.is_file() else sorted(target.glob("*.sarif"))
    if not sarif_files:
        print(f"No .sarif files found in {target}; skipping filter.")
        return 0

    for sarif in sarif_files:
        removed, kept = filter_sarif_file(sarif)
        print(f"Filtered {removed} third-party _deps alerts from {sarif} ({kept} kept)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
