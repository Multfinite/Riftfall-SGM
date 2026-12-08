"""Optional sink: mirror planet.progress/1 into graph-process-visualizer (REST).

No external dependencies. Failures are swallowed (visualization must not break generation).
"""

from __future__ import annotations

import json
import os
import urllib.request
from typing import Any


def _post_json(url: str, payload: dict[str, Any], timeout: float = 5.0) -> dict[str, Any] | None:
    data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", "ignore")
            return json.loads(raw) if raw else {}
    except Exception:
        return None


def _put_json(url: str, payload: dict[str, Any], timeout: float = 5.0) -> dict[str, Any] | None:
    data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"}, method="PUT")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", "ignore")
            return json.loads(raw) if raw else {}
    except Exception:
        return None


class GraphProcessVizSink:
    """Best-effort mirror of ProgressReporter state into graph-process-visualizer."""

    def __init__(self, base_url: str, process_id: str, *, name: str = "planet-gen") -> None:
        self.base_url = base_url.rstrip("/")
        self.process_id = process_id
        self.name = name
        self._created = False
        self._known_nodes: set[str] = set()

    @classmethod
    def from_env(cls, *, default_name: str = "planet-gen") -> "GraphProcessVizSink | None":
        url = os.environ.get("GRAPH_PROCESS_VIZ_URL") or os.environ.get("PLANETGEN_GRAPH_VIZ_URL")
        if not url:
            return None
        pid = os.environ.get("GRAPH_PROCESS_VIZ_PROCESS_ID") or os.environ.get("PLANETGEN_GRAPH_VIZ_ID") or ""
        if not pid:
            # stable-ish default per run name
            pid = f"{default_name}-{os.environ.get('PLANETGEN_RUN_ID','run')}"
        return cls(url, pid, name=default_name)

    def _url(self, path: str) -> str:
        return self.base_url + path

    def ensure_process(self, stage_names: list[str], *, direction: str = "LR", meta: dict[str, Any] | None = None) -> None:
        nodes = []
        edges = []
        for i, name in enumerate(stage_names):
            nodes.append({
                "id": name,
                "label": name,
                "status": "pending",
                "data": {"progress": 0, "description": "pending"},
            })
            if i > 0:
                edges.append({"id": f"e-{stage_names[i-1]}-{name}", "source": stage_names[i-1], "target": name})
        graph = {"nodes": nodes, "edges": edges, "meta": {"graphType": "state-machine", "direction": direction, **(meta or {})}}
        payload = {"id": self.process_id, "name": self.name, "graph": graph}
        res = _post_json(self._url("/api/processes"), payload)
        if res is None:
            # maybe exists -> replace snapshot
            _put_json(self._url(f"/api/processes/{self.process_id}/graph"), {"nodes": nodes, "edges": edges, "meta": graph["meta"], "name": self.name})
        self._created = True
        self._known_nodes = set(stage_names)

    def ensure_node(self, node_id: str, label: str | None = None) -> None:
        if node_id in self._known_nodes:
            return
        _post_json(self._url(f"/api/processes/{self.process_id}/patch"), {
            "ops": [{"op": "addNode", "payload": {"id": node_id, "label": label or node_id, "status": "pending", "data": {"progress": 0}}}]
        })
        self._known_nodes.add(node_id)

    def state(self, node_id: str, *, status: str | None = None, progress: float | None = None, message: str | None = None, extra: dict[str, Any] | None = None) -> None:
        if not self._created:
            return
        self.ensure_node(node_id, label=node_id)
        data: dict[str, Any] = {}
        if progress is not None:
            data["progress"] = max(0.0, min(100.0, float(progress)))
        if message:
            data["description"] = str(message)
        if extra:
            data.update(extra)
        payload: dict[str, Any] = {"nodeId": node_id}
        if status is not None:
            payload["status"] = status
        if data:
            payload["data"] = data
        _post_json(self._url(f"/api/processes/{self.process_id}/state"), payload)

    def mark_done(self, node_id: str, message: str | None = None) -> None:
        self.state(node_id, status="done", progress=100.0, message=message or "done")

    def mark_failed(self, node_id: str, message: str | None = None) -> None:
        self.state(node_id, status="error", message=message or "failed")