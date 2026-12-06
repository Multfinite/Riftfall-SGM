"""Детерминированные ГПСЧ: алгоритм и сид — оба параметра генерации.

Модуль `random` намеренно не используется: его алгоритм и порядок вызовов
меняются между версиями Python, а нам нужна побайтовая воспроизводимость карт.
Алгоритм выбирается по имени (`--rng`), потому что смена алгоритма — такое же
изменение входа, как смена сида: карта станет другой, и это должно быть видно
в отчёте, а не выясняться догадкой.

Общий каркас `_Stream` реализует равномерное распределение, целые и выбор
поверх одного метода `_next_u32`, поэтому новый алгоритм — это состояние и
один метод, а не копия всего файла.
"""

MASK64 = (1 << 64) - 1
MASK32 = (1 << 32) - 1
TWO32 = 4294967296.0


def splitmix64(x: int) -> int:
    """Один шаг splitmix64: перемешивает 64-битное слово."""
    x = (x + 0x9E3779B97F4A7C15) & MASK64
    z = x
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
    return z ^ (z >> 31)


def stream_seed(seed: int, stage: str) -> int:
    """Отдельный поток на стадию: правка одной стадии не сдвигает остальные."""
    h = seed & MASK64
    for byte in stage.encode("utf-8"):
        h = splitmix64(h ^ byte)
    return splitmix64(h)


class Stream:
    """Общая часть: поверх `_next_u32` строятся все удобные методы."""

    name = "abstract"

    def _next_u32(self) -> int:  # pragma: no cover - переопределяется
        raise NotImplementedError

    def next_u32(self) -> int:
        return self._next_u32()

    def uniform(self) -> float:
        """Равномерное на [0, 1)."""
        return self._next_u32() / TWO32

    def uniform_range(self, lo: float, hi: float) -> float:
        return lo + (hi - lo) * self.uniform()

    def randint(self, lo: int, hi: int) -> int:
        """Целое на [lo, hi] без смещения: отбраковка лишних значений."""
        span = hi - lo + 1
        if span <= 0:
            raise ValueError("пустой диапазон")
        limit = 4294967296 - (4294967296 % span)
        while True:
            value = self._next_u32()
            if value < limit:
                return lo + value % span

    def choice(self, items):
        if not items:
            raise ValueError("пустой выбор")
        return items[self.randint(1, len(items)) - 1]

    def shuffled(self, items):
        """Новый список: перемешивание Фишера—Йетса по нашему потоку."""
        result = list(items)
        for i in range(len(result) - 1, 0, -1):
            j = self.randint(1, i + 1) - 1
            result[i], result[j] = result[j], result[i]
        return result


class Pcg32(Stream):
    """PCG32: основной алгоритм — быстрый, состояние 64 бита, выход 32."""

    name = "pcg32"
    MULT = 6364136223846793005

    def __init__(self, seed: int, stage: str):
        base = stream_seed(seed, stage)
        self.state = 0
        self.inc = ((splitmix64(base ^ 0x9E3779B97F4A7C15) << 1) | 1) & MASK64
        self._next_u32()
        self.state = (self.state + base) & MASK64
        self._next_u32()

    def _next_u32(self) -> int:
        old = self.state
        self.state = (old * self.MULT + self.inc) & MASK64
        xorshifted = (((old >> 18) ^ old) >> 27) & MASK32
        rot = old >> 59
        return ((xorshifted >> rot) | (xorshifted << ((-rot) & 31))) & MASK32


class SplitMix64Stream(Stream):
    """Поток splitmix64: медленнее, но тривиален — эталон для сверки и отладки."""

    name = "splitmix64"

    def __init__(self, seed: int, stage: str):
        self.state = stream_seed(seed, stage)

    def _next_u32(self) -> int:
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK64
        return splitmix64(self.state) >> 32


ALGORITHMS = {
    Pcg32.name: Pcg32,
    SplitMix64Stream.name: SplitMix64Stream,
}

DEFAULT_ALGORITHM = Pcg32.name


def algorithms() -> list[str]:
    """Имена доступных алгоритмов, в устойчивом порядке."""
    return sorted(ALGORITHMS)


def create(seed: int, stage: str, algorithm: str = DEFAULT_ALGORITHM) -> Stream:
    """Создаёт поток указанного алгоритма. Неизвестное имя — явная ошибка."""
    try:
        factory = ALGORITHMS[algorithm]
    except KeyError:
        raise ValueError(
            f"неизвестный алгоритм ГСЧ {algorithm!r}; доступны: {', '.join(algorithms())}"
        ) from None
    return factory(seed, stage)
