"""Python-порты встроенных шумовых плагинов Riftfall SGM (spec v2.0 §6).

Источник формул — C++-заголовки `include/riftfall/sgm/noise/plugins/*.hpp`:
`value`, `perlin`, `simplex`, `ridged_simplex`, `curl`, `gabor`. Хэши и
домены совпадают с C++ (FNV-1a 64 + splitmix64), координаты lon/lat —
радианы, `z` — вспомогательная ось (в шуме контуров плит не используется).

Зачем порт: в Python-генераторе до этого был только сферический value-fBm
(`field.make_sphere_fbm`). Для многоалгоритмического шума контуров плит
используются все доступные алгоритмы: fBm, value, perlin, simplex,
ridged_simplex, curl и два экземпляра Gabor (sparse-convolution).
"""
from __future__ import annotations

import math
from typing import Callable

from .field import make_sphere_fbm
from .rng import create

MASK64 = (1 << 64) - 1
FNV_OFFSET = 14695981039346656037
FNV_PRIME = 1099511628211
TWO_PI = 6.28318530717958647692
INV_2POW53 = 1.0 / 9007199254740992.0


def fnv1a64(text: str) -> int:
    h = FNV_OFFSET
    for byte in text.encode("utf-8"):
        h ^= byte
        h = (h * FNV_PRIME) & MASK64
    return h


def mix64(x: int) -> int:
    x &= MASK64
    x ^= x >> 30
    x = (x * 0xBF58476D1CE4E5B9) & MASK64
    x ^= x >> 27
    x = (x * 0x94D049BB133111EB) & MASK64
    x ^= x >> 31
    return x & MASK64


def derive_seed(seed: int, domain: str) -> int:
    """Отдельный 64-битный сид слоя от главного сида и домена."""
    return mix64(fnv1a64(domain) ^ (int(seed) & MASK64))


def _lattice_hash(domain: str, layer_seed: int, ix: int, iy: int, iz: int,
                  octave: int) -> int:
    domain_hash = fnv1a64(domain)
    h = mix64(domain_hash ^ (layer_seed & MASK64))
    h = mix64(h ^ (((ix & MASK64) * 0x9E3779B97F4A7C15) & MASK64))
    h = mix64(h ^ (((iy & MASK64) * 0xC2B2AE3D27D4EB4F) & MASK64))
    h = mix64(h ^ (((iz & MASK64) * 0x165667B19E3779F9) & MASK64))
    h = mix64(h ^ (((octave & MASK64) + 0x9E3779B97F4A7C15) & MASK64))
    return h


_GRADS3 = (
    (1.0, 1.0, 0.0), (-1.0, 1.0, 0.0), (1.0, -1.0, 0.0), (-1.0, -1.0, 0.0),
    (1.0, 0.0, 1.0), (-1.0, 0.0, 1.0), (1.0, 0.0, -1.0), (-1.0, 0.0, -1.0),
    (0.0, 1.0, 1.0), (0.0, -1.0, 1.0), (0.0, 1.0, -1.0), (0.0, -1.0, -1.0),
)


def _grad_dot3(h: int, dx: float, dy: float, dz: float) -> float:
    g = _GRADS3[h % 12]
    return g[0] * dx + g[1] * dy + g[2] * dz


def _fade(t: float) -> float:
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0)


def _smoothstep(t: float) -> float:
    return t * t * (3.0 - 2.0 * t)


def _clamp_lattice(x: float) -> float:
    return max(-1.0e9, min(1.0e9, x))


# ───────────────────────── value ─────────────────────────

def _value_noise3d(x: float, y: float, z: float, layer_seed: int,
                   octave: int) -> float:
    x, y, z = _clamp_lattice(x), _clamp_lattice(y), _clamp_lattice(z)
    fx, fy, fz = math.floor(x), math.floor(y), math.floor(z)
    ix, iy, iz = int(fx), int(fy), int(fz)
    u = _smoothstep(x - fx)
    v = _smoothstep(y - fy)
    w = _smoothstep(z - fz)

    def lat(a: int, b: int, c: int) -> float:
        h = _lattice_hash("riftfall::sgm::noise::value", layer_seed, a, b, c, octave)
        return (h >> 11) * INV_2POW53 * 2.0 - 1.0

    c000 = lat(ix, iy, iz)
    c100 = lat(ix + 1, iy, iz)
    c010 = lat(ix, iy + 1, iz)
    c110 = lat(ix + 1, iy + 1, iz)
    c001 = lat(ix, iy, iz + 1)
    c101 = lat(ix + 1, iy, iz + 1)
    c011 = lat(ix, iy + 1, iz + 1)
    c111 = lat(ix + 1, iy + 1, iz + 1)
    x00 = c000 + u * (c100 - c000)
    x10 = c010 + u * (c110 - c010)
    x01 = c001 + u * (c101 - c001)
    x11 = c011 + u * (c111 - c011)
    return (x00 + v * (x10 - x00)) * (1.0 - w) + (x01 + v * (x11 - x01)) * w


def value_noise(lon: float, lat: float, seed: int, *, frequency: float = 1.0,
                octaves: int = 3, lacunarity: float = 2.0, gain: float = 0.5,
                z: float = 0.0) -> float:
    freq, amp, total, norm = frequency, 1.0, 0.0, 0.0
    for octave in range(max(1, min(8, int(octaves)))):
        radial = freq
        total += amp * _value_noise3d(
            math.cos(lon) * radial, math.sin(lon) * radial,
            (lat + z) * radial, seed, octave)
        norm += amp
        freq *= lacunarity
        amp *= gain
    return max(-1.0, min(1.0, total / norm if norm > 0.0 else 0.0))


# ───────────────────────── perlin / curl / ridged ─────────────────────────

def _gradient_noise3d(domain: str, x: float, y: float, z: float,
                      layer_seed: int, octave: int) -> float:
    x, y, z = _clamp_lattice(x), _clamp_lattice(y), _clamp_lattice(z)
    fx, fy, fz = math.floor(x), math.floor(y), math.floor(z)
    ix, iy, iz = int(fx), int(fy), int(fz)
    tx, ty, tz = x - fx, y - fy, z - fz
    u, v, w = _fade(tx), _fade(ty), _fade(tz)

    def dot(a: int, b: int, c: int, dx: float, dy: float, dz: float) -> float:
        h = _lattice_hash(domain, layer_seed, a, b, c, octave)
        return _grad_dot3(h, dx, dy, dz)

    c000 = dot(ix, iy, iz, tx, ty, tz)
    c100 = dot(ix + 1, iy, iz, tx - 1.0, ty, tz)
    c010 = dot(ix, iy + 1, iz, tx, ty - 1.0, tz)
    c110 = dot(ix + 1, iy + 1, iz, tx - 1.0, ty - 1.0, tz)
    c001 = dot(ix, iy, iz + 1, tx, ty, tz - 1.0)
    c101 = dot(ix + 1, iy, iz + 1, tx - 1.0, ty, tz - 1.0)
    c011 = dot(ix, iy + 1, iz + 1, tx, ty - 1.0, tz - 1.0)
    c111 = dot(ix + 1, iy + 1, iz + 1, tx - 1.0, ty - 1.0, tz - 1.0)
    x00 = c000 + u * (c100 - c000)
    x10 = c010 + u * (c110 - c010)
    x01 = c001 + u * (c101 - c001)
    x11 = c011 + u * (c111 - c011)
    return (x00 + v * (x10 - x00)) * (1.0 - w) + (x01 + v * (x11 - x01)) * w


def perlin_noise(lon: float, lat: float, seed: int, *, frequency: float = 1.0,
                 octaves: int = 3, lacunarity: float = 2.0, gain: float = 0.5,
                 z: float = 0.0) -> float:
    freq, amp, total, norm = frequency, 1.0, 0.0, 0.0
    for octave in range(max(1, min(8, int(octaves)))):
        radial = freq
        total += amp * _gradient_noise3d(
            "riftfall::sgm::noise::perlin",
            math.cos(lon) * radial, math.sin(lon) * radial,
            (lat + z) * radial, seed, octave)
        norm += amp
        freq *= lacunarity
        amp *= gain
    value = (total / norm if norm > 0.0 else 0.0) * 0.5  # C++ perlin scale
    return max(-1.0, min(1.0, value))


def curl_potential(lon: float, lat: float, seed: int, *,
                   frequency: float = 0.5, z: float = 0.0) -> float:
    psi = _gradient_noise3d(
        "riftfall::sgm::noise::curl",
        math.cos(lon) * frequency, math.sin(lon) * frequency,
        (lat + z) * frequency, seed, 0)
    value = psi * 0.5
    return max(-1.0, min(1.0, value))


def ridged_simplex_noise(lon: float, lat: float, seed: int, *,
                         frequency: float = 1.0, octaves: int = 3,
                         lacunarity: float = 2.0, gain: float = 0.5,
                         z: float = 0.0) -> float:
    freq, amp, total, norm = frequency, 1.0, 0.0, 0.0
    for octave in range(max(1, min(8, int(octaves)))):
        radial = freq
        n = _gradient_noise3d(
            "riftfall::sgm::noise::ridged_simplex",
            math.cos(lon) * radial, math.sin(lon) * radial,
            (lat + z) * radial, seed, octave)
        ridge = 1.0 - abs(max(-1.0, min(1.0, n)))
        total += amp * ridge * ridge
        norm += amp
        freq *= lacunarity
        amp *= gain
    return max(0.0, min(1.0, total / norm if norm > 0.0 else 0.0))


# ───────────────────────── simplex ─────────────────────────

def _simplex_grad2d(h: int, dx: float, dy: float) -> float:
    grads = ((1.0, 1.0), (-1.0, 1.0), (1.0, -1.0), (-1.0, -1.0),
             (1.0, 0.0), (-1.0, 0.0), (0.0, 1.0), (0.0, -1.0))
    g = grads[h % 8]
    return g[0] * dx + g[1] * dy


def _simplex_noise3d(xin: float, yin: float, zin: float, layer_seed: int,
                     octave: int) -> float:
    xin, yin, zin = _clamp_lattice(xin), _clamp_lattice(yin), _clamp_lattice(zin)
    f3, g3 = 1.0 / 3.0, 1.0 / 6.0
    s = (xin + yin + zin) * f3
    fi, fj, fk = math.floor(xin + s), math.floor(yin + s), math.floor(zin + s)
    i, j, k = int(fi), int(fj), int(fk)
    t = (fi + fj + fk) * g3
    x0, y0, z0 = xin - (fi - t), yin - (fj - t), zin - (fk - t)
    if x0 >= y0:
        if y0 >= z0:
            i1, j1, k1, i2, j2, k2 = 1, 0, 0, 1, 1, 0
        elif x0 >= z0:
            i1, j1, k1, i2, j2, k2 = 1, 0, 0, 1, 0, 1
        else:
            i1, j1, k1, i2, j2, k2 = 0, 0, 1, 1, 0, 1
    else:
        if y0 < z0:
            i1, j1, k1, i2, j2, k2 = 0, 0, 1, 0, 1, 1
        elif x0 < z0:
            i1, j1, k1, i2, j2, k2 = 0, 1, 0, 0, 1, 1
        else:
            i1, j1, k1, i2, j2, k2 = 0, 1, 0, 1, 1, 0
    x1, y1, z1 = x0 - i1 + g3, y0 - j1 + g3, z0 - k1 + g3
    x2, y2, z2 = x0 - i2 + 2.0 * g3, y0 - j2 + 2.0 * g3, z0 - k2 + 2.0 * g3
    x3, y3, z3 = x0 - 1.0 + 3.0 * g3, y0 - 1.0 + 3.0 * g3, z0 - 1.0 + 3.0 * g3

    def term(a: int, b: int, c: int, dx: float, dy: float, dz: float) -> float:
        t0 = 0.5 - dx * dx - dy * dy - dz * dz
        if t0 <= 0.0:
            return 0.0
        t0 *= t0
        h = _lattice_hash("riftfall::sgm::noise::simplex", layer_seed, a, b, c, octave)
        return t0 * t0 * _grad_dot3(h, dx, dy, dz)

    n = (term(i, j, k, x0, y0, z0)
         + term(i + i1, j + j1, k + k1, x1, y1, z1)
         + term(i + i2, j + j2, k + k2, x2, y2, z2)
         + term(i + 1, j + 1, k + 1, x3, y3, z3))
    return 32.0 * n


def simplex_noise(lon: float, lat: float, seed: int, *, frequency: float = 1.0,
                  octaves: int = 3, lacunarity: float = 2.0, gain: float = 0.5,
                  z: float = 0.0) -> float:
    freq, amp, total, norm = frequency, 1.0, 0.0, 0.0
    for octave in range(max(1, min(8, int(octaves)))):
        radial = freq
        total += amp * _simplex_noise3d(
            math.cos(lon) * radial, math.sin(lon) * radial,
            (lat + z) * radial, seed, octave)
        norm += amp
        freq *= lacunarity
        amp *= gain
    return max(-1.0, min(1.0, total / norm if norm > 0.0 else 0.0))


# ───────────────────────── gabor ─────────────────────────

def gabor_default_angle(layer_seed: int) -> float:
    h = mix64(fnv1a64("riftfall::sgm::noise::gabor::angle") ^ (layer_seed & MASK64))
    return ((h & 0xFFFF) / 65536.0) * TWO_PI


def _gabor_rand01(cell_hash: int, salt: int) -> float:
    x = mix64(cell_hash ^ (((salt * 0x9E3779B97F4A7C15) + 0xD1B54A32D192ED03) & MASK64))
    return (x >> 11) * INV_2POW53


def _wrap_lon(lon: float) -> float:
    w = math.fmod(lon, TWO_PI)
    if w < 0.0:
        w += TWO_PI
    return w


def _wrap_signed(d: float) -> float:
    return d - TWO_PI * round(d / TWO_PI)


class GaborNoise:
    """Sparse-convolution Gabor noise (Lagarias-style) — порт gabor.hpp."""

    def __init__(self, layer_seed: int, *, frequency: float = 2.0,
                 anisotropy: float = 1.0, sigma: float = 0.5,
                 phase: float = 0.0):
        self.seed = int(layer_seed) & MASK64
        self.frequency = max(1e-9, float(frequency))
        self.anisotropy = max(1e-9, float(anisotropy))
        self.sigma = max(1e-9, float(sigma))
        self.phase = float(phase)
        self._cache: dict[tuple[int, int], tuple[float, float, float, float]] = {}
        self._theta = gabor_default_angle(self.seed)
        self._ca = math.cos(self._theta)
        self._sa = math.sin(self._theta)

    def _impulse(self, a: int, b: int) -> tuple[float, float, float, float]:
        key = (a, b)
        cached = self._cache.get(key)
        if cached is not None:
            return cached
        h = mix64(fnv1a64("riftfall::sgm::noise::gabor::cell") ^ self.seed)
        h = mix64(h ^ (((a & MASK64) * 0x9E3779B97F4A7C15) & MASK64))
        h = mix64(h ^ (((b & MASK64) * 0xC2B2AE3D27D4EB4F) & MASK64))
        r1 = _gabor_rand01(h, 1)
        r2 = _gabor_rand01(h, 2)
        r3 = _gabor_rand01(h, 3)
        r4 = _gabor_rand01(h, 4)
        # Смещение/вес/фаза задаются в долях ячейки; ячейка зависит от sigma.
        impulse = (0.5 + (r1 - 0.5), 0.5 + (r2 - 0.5), 2.0 * r3 - 1.0,
                   TWO_PI * r4)
        self._cache[key] = impulse
        return impulse

    def sample(self, lon: float, lat: float) -> float:
        sigma = self.sigma
        cell = 1.5 * sigma
        m_real = TWO_PI / cell
        lon_cells = max(1, min(65536, int(math.floor(m_real + 0.5))))
        dlon = TWO_PI / lon_cells
        dlat = dlon
        scale_min = min(1.0, self.anisotropy)
        support = 5.3 * sigma / max(1e-9, scale_min)
        ratio = support / dlon
        na = max(1, min(8, int(math.ceil(ratio)) if ratio > 0.0 else 1))
        nb = na
        lon_wrapped = _wrap_lon(lon)
        a0 = int(math.floor(lon_wrapped / dlon))
        a0 = max(0, min(lon_cells - 1, a0))
        b0 = int(math.floor(max(-1.0e6, min(1.0e6, lat)) / dlat))
        inv_sigma = 1.0 / sigma
        aniso_over_sigma = self.anisotropy * inv_sigma
        ca, sa = self._ca, self._sa
        freq = self.frequency
        phase = self.phase

        def accumulate(a: int, b: int, sum_acc: float, energy_acc: float):
            r1, r2, weight, impulse_phase = self._impulse(a, b)
            lon_imp = (a + r1) * dlon
            lat_imp = (b + r2) * dlat
            d_lon = _wrap_signed(lon_wrapped - lon_imp)
            d_lat = lat - lat_imp
            u = d_lon * ca + d_lat * sa
            v = -d_lon * sa + d_lat * ca
            su = u * inv_sigma
            sv = v * aniso_over_sigma
            env = math.exp(-0.5 * (su * su + sv * sv))
            if env <= 0.0:
                return sum_acc, energy_acc
            carrier = math.cos(TWO_PI * freq * u + impulse_phase + phase)
            return (sum_acc + weight * env * carrier,
                    energy_acc + env * env)

        total = 0.0
        energy = 0.0
        if 2 * na + 1 >= lon_cells:
            bs = range(b0 - nb, b0 + nb + 1)
            for a in range(lon_cells):
                for b in bs:
                    total, energy = accumulate(a, b, total, energy)
        else:
            for da in range(-na, na + 1):
                a = (a0 + da) % lon_cells
                for db in range(-nb, nb + 1):
                    total, energy = accumulate(a, b0 + db, total, energy)
        if energy <= 0.0:
            return 0.0
        return max(-1.0, min(1.0, total / math.sqrt(energy)))


def gabor_noise(lon: float, lat: float, seed: int, *, frequency: float = 2.0,
                anisotropy: float = 1.0, sigma: float = 0.5,
                phase: float = 0.0) -> float:
    return GaborNoise(seed, frequency=frequency, anisotropy=anisotropy,
                      sigma=sigma, phase=phase).sample(lon, lat)


# ───────────────────────── итоговый стек шума ─────────────────────────

class EdgeNoiseStack:
    """Многоалгоритмический шум контуров плит.

    Суммирует все доступные алгоритмы: сферический fBm (`make_sphere_fbm`),
    value, perlin, simplex, ridged_simplex, curl-потенциал и два Gabor
    (sparse-convolution) с разными частотами/анизотропией/сидами. Результат
    нормирован в [-1, 1]; вклад каждого алгоритма — в `weights`.
    """

    SOURCES = ("fbm", "value", "perlin", "simplex", "ridged_simplex",
               "curl", "gabor_a", "gabor_b")
    WEIGHTS = {
        "fbm": 0.22,
        "value": 0.07,
        "perlin": 0.11,
        "simplex": 0.11,
        "ridged_simplex": 0.09,
        "curl": 0.04,
        "gabor_a": 0.18,
        "gabor_b": 0.18,
    }

    def __init__(self, seed: int, algorithm: str, params):
        self.seed = int(seed) & MASK64
        self.wavelength_deg = max(0.5, float(params.plate_edge_meander_wavelength_deg))
        wavelength_rad = math.radians(self.wavelength_deg)
        base_freq = 1.0 / wavelength_rad
        octaves = int(params.noise_octaves)
        gain = float(params.noise_gain)
        lacunarity = 2.0

        rng = create(self.seed, "edge-noise", algorithm)
        base_cells = max(2, int(round(114.6 / self.wavelength_deg)))
        fbm = make_sphere_fbm(rng, base_cells, octaves=octaves, gain=gain,
                              max_cells=int(params.max_noise_cells))
        self._fbm = fbm
        self._value_seed = derive_seed(self.seed, "edge-noise::value")
        self._perlin_seed = derive_seed(self.seed, "edge-noise::perlin")
        self._simplex_seed = derive_seed(self.seed, "edge-noise::simplex")
        self._ridged_seed = derive_seed(self.seed, "edge-noise::ridged")
        self._curl_seed = derive_seed(self.seed, "edge-noise::curl")
        self._octaves = max(1, min(8, octaves))
        self._gain = max(0.01, min(0.99, gain))
        self._lacunarity = lacunarity
        self._base_freq = base_freq
        wl = wavelength_rad
        self._gabor_a = GaborNoise(
            derive_seed(self.seed, "edge-noise::gabor_a"),
            frequency=base_freq * 0.65, anisotropy=2.5,
            sigma=max(0.12, wl * 1.8), phase=0.0)
        self._gabor_b = GaborNoise(
            derive_seed(self.seed, "edge-noise::gabor_b"),
            frequency=base_freq * 1.35, anisotropy=4.0,
            sigma=max(0.08, wl * 1.1), phase=0.7)

    def sample(self, lon: float, lat: float) -> float:
        """lon, lat в радианах; результат в [-1, 1]."""
        lo, la = float(lon), float(lat)
        cl = math.cos(la)
        fbm_val = self._fbm(cl * math.cos(lo), cl * math.sin(lo), math.sin(la))
        freq = self._base_freq
        octs, gain, lac = self._octaves, self._gain, self._lacunarity
        values = {
            "fbm": fbm_val,
            "value": value_noise(lo, la, self._value_seed, frequency=freq,
                                 octaves=octs, lacunarity=lac, gain=gain),
            "perlin": perlin_noise(lo, la, self._perlin_seed, frequency=freq,
                                   octaves=octs, lacunarity=lac, gain=gain),
            "simplex": simplex_noise(lo, la, self._simplex_seed, frequency=freq,
                                     octaves=octs, lacunarity=lac, gain=gain),
            "ridged_simplex": ridged_simplex_noise(
                lo, la, self._ridged_seed, frequency=freq, octaves=octs,
                lacunarity=lac, gain=gain) * 2.0 - 1.0,
            "curl": curl_potential(lo, la, self._curl_seed, frequency=freq * 0.5),
            "gabor_a": self._gabor_a.sample(lo, la),
            "gabor_b": self._gabor_b.sample(lo, la),
        }
        total = sum(self.WEIGHTS[name] * values[name] for name in self.SOURCES)
        return max(-1.0, min(1.0, total))

    __call__ = sample


def make_edge_noise_stack(seed: int, algorithm: str, params) -> EdgeNoiseStack:
    return EdgeNoiseStack(seed, algorithm, params)
