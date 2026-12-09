import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from worldsim.plugins import PluginRegistry, PluginSpec, PHASE_SIM_TICK


def test_toposort_by_depends_then_id():
    reg = PluginRegistry()
    reg.register(PluginSpec(id="b.second", name="B", sphere="energy", phases=(PHASE_SIM_TICK,), depends_on=("a.first",)))
    reg.register(PluginSpec(id="a.first", name="A", sphere="energy", phases=(PHASE_SIM_TICK,)))
    reg.register(PluginSpec(id="c.third", name="C", sphere="energy", phases=(PHASE_SIM_TICK,)))
    order = [p.id for p in reg.list(phase=PHASE_SIM_TICK)]
    assert order == ["a.first", "b.second", "c.third"]


if __name__ == "__main__":
    test_toposort_by_depends_then_id()
    print("ok")
