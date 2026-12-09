from __future__ import annotations

import json
import os
import urllib.request
from typing import Any


class GraphProcessVizSink:
    def __init__(self, base_url: str, process_id: str):
        self.base_url = base_url.rstrip("/")
        self.process_id = process_id

    @classmethod
    def from_env(cls) -> "GraphProcessVizSink | None":
        url = os.environ.get("GRAPH_PROCESS_VIZ_URL") or os.environ.get("GRAPH_VIZ_URL")
        pid = os.environ.get("GRAPH_PROCESS_VIZ_PROCESS_ID") or os.environ.get("GRAPH_VIZ_ID")
        if not url or not pid:
            return None
        return cls(url, pid)

    def post(self, payload: dict[str, Any]) -> None:
        url = f"{self.base_url}/api/processes/{self.process_id}/events"
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"}, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=2) as resp:
                resp.read()
        except Exception:
            # Visualization is best-effort.
            return
