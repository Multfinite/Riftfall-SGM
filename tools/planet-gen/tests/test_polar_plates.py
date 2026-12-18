"""Полюсные плиты-шапки: одно трёхзначное решение на оба полюса [А]."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from planetgen.params import POLAR_PLATE_MODES, PlanetParams
from planetgen.plates import build_plates

CAP_RADIUS = 6.0


def cap_count(mode: str, seed: int = 7) -> int:
    plates = build_plates(seed, 360.0, 180.0, 12, "pcg32",
                          polar_plates=mode, cap_radius_deg=CAP_RADIUS)
    return sum(1 for p in plates if abs(p.radius_deg - CAP_RADIUS) < 1e-9)


def test_modes():
    assert {"must", "never", "random"} == set(POLAR_PLATE_MODES)
    assert cap_count("must") == 2, "must: шапки на обоих полюсах"
    assert cap_count("never") == 0, "never: шапок нет"
    a, b = cap_count("random"), cap_count("random")
    assert a == b, "random детерминирован по сиду"
    print("modes ok")


def test_invalid_and_insufficient():
    try:
        PlanetParams(polar_plates="sometimes").validate()
        raise AssertionError("неизвестный режим принят")
    except ValueError:
        pass
    try:
        PlanetParams(polar_plates="must", plates_min=2, plates_max=2).validate()
        raise AssertionError("must с двумя плитами принят")
    except ValueError:
        pass
    try:
        build_plates(7, 360.0, 180.0, 2, "pcg32", polar_plates="must")
        raise AssertionError("must с двумя плитами не отклонён")
    except ValueError:
        pass
    # Один режим на оба полюса: отдельных флагов севера/юга больше нет.
    assert not hasattr(PlanetParams(), "plate_north_pole")
    assert not hasattr(PlanetParams(), "plate_south_pole")
    print("invalid ok")


if __name__ == "__main__":
    test_modes()
    test_invalid_and_insufficient()
