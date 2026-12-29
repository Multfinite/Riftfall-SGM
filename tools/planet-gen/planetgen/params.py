"""Параметры генерации: всё, что меняет карту, задаётся явно.

Правило простое: если параметр влияет на результат, он живёт здесь, а не
константой в коде. Иначе карту нельзя воспроизвести по описанию, и «почему
в прошлый раз было иначе» становится неразрешимым вопросом.

Параметры делятся на три группы:

* **что строим** — число плит, скорости, доля суши;
* **как выглядит** — ширина поясов, подъём, шум, искажение пространства;
* **как считаем** — сетка и шаг поясов (это не свойство планеты, а разрешение
  расчёта; при импорте оно восстанавливается из карт).
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field


POLAR_PLATE_MODES = frozenset({"must", "never", "random"})


@dataclass
class PlanetParams:
    """Полный набор параметров генерации планеты."""

    # Число плит: None/None — авторежим, число плит — случайная величина по
    # сиду без верхнего предела (геометрическое распределение, см. plates.py).
    # Явное `--plates N` или `--plates-range MIN MAX` задаёт точное/диапазонное
    # число для воспроизводимости и тестов.
    plates_min: int | None = None
    plates_max: int | None = None

    # Плиты-шапки на полюсах: одно решение на ОБА полюса, три состояния [А]:
    # "must"   - шапки обязательно на обоих полюсах;
    # "never"  - шапок нет ни на одном полюсе;
    # "random" - как сгенерируется по сиду (детерминированная жеребьёвка).
    # Зерно шапки ставится точно в полюс, и ячейка на сфере получается
    # круговой шапкой вокруг него.
    polar_plates: str = "random"

    # Целевое число точек в контуре плиты. Пол — число углов ячейки: меньше
    # точек, чем углов, нельзя, иначе плита перестанет покрывать карту.
    plate_points_min: int = 24
    plate_points_max: int = 160

    # Разброс площадей: множители площади относительно средней.
    # `1…1` — все плиты примерно равны; `0.1…10` — самая большая отличается
    # от самой малой не более чем в 100 раз.
    plate_area_spread_min: float = 0.1
    plate_area_spread_max: float = 10.0

    # Скорости плит: диапазон в °/Myr. Если задан explicit — берётся он,
    # потому что «хочу конкретную скорость у конкретной плиты» сильнее диапазона.
    omega_min: float = 0.05
    omega_max: float = 0.60
    omega_explicit: list[float] = field(default_factory=list)

    # Доля суши от площади карты. Уровень моря подбирается под неё, а не наоборот.
    land_fraction: float = 0.30

    # Спин планеты — вращение тела целиком (спека Г §4), поэтому скаляры,
    # а не карта. Направление [А] (КВУ, 25.11.2026, вариант A): retrograde=false
    # — prograde, retrograde=true — обратное; флаг не меняет канон периода > 0.
    # Варианты «знак периода» и «строка направления» отклонены.
    rotation_period_seconds: float = 86400.0
    rotation_axis_tilt_deg: float = 0.0
    rotation_axis_azimuth_deg: float = 0.0
    rotation_retrograde: bool = False
    rotation_tidal_lock: bool = False

    # Орбита и сезоны (docs/design/orbit-seasons-sea-ice/README.md §4.1).
    orbit_eccentricity: float = 0.0
    orbit_perihelion_longitude_deg: float = 0.0
    orbit_period_days: float = 365.25
    heat_capacity_ocean_j_m2_k: float = 2.0e8
    heat_capacity_land_j_m2_k: float = 5.0e6

    # Морской лёд и ледовые барьеры (docs/design/orbit-seasons-sea-ice/README.md §4.2).
    sea_ice_enabled: bool = True
    sea_ice_freeze_temp_c: float = -1.9
    sea_ice_growth_m_per_day_k: float = 0.003
    sea_ice_melt_m_per_day_k: float = 0.010
    sea_ice_max_thickness_m: float = 3.0
    sea_ice_full_fraction_thickness_m: float = 0.5
    ice_bridge_enabled: bool = True
    ice_bridge_fraction_threshold: float = 0.9
    ice_bridge_thickness_threshold_m: float = 0.5
    ice_albedo_passes: int = 2
    ice_ocean_passes: int = 2

    # Звезда и орбита [Г] (SW-0034, 25-26.11.2026): явные параметры.
    # Проектные дефолты планеты (не Земля): L=40 Lsun, a=2.5 AU, s0Scale=1.
    # S0 = SOLAR_CONSTANT * L/a^2 * s0_scale = 1361 * 6.4 = 8710.4 W/m^2.
    # При таких S0 Earth-like экватор требует сильной компенсации
    # (albedo/transport/greenhouse_forcing) — см. climate-параметры ниже.
    star_distance_au: float = 2.5
    bond_albedo: float = 0.85
    star_spectral_class: str = "A0V"
    star_luminosity_lsun: float = 40.0
    star_teff_k: float = 9600.0
    # Масштаб солнечной постоянной (D0-2): S0 = SOLAR_CONSTANT * L/a^2 * s0_scale.
    s0_scale: float = 1.0

    # Климатические параметры расчёта (D0-1: конфигурируемые; не-конфигурируемые
    # только физ/мат константы типа sigma/pi).
    # Проектные дефолты планеты: L=40 Lsun, a=2.5 AU, s0Scale=1 => S0=8710.4 W/m^2.
    # При таком S0 Earth-like экватор (~27°C) получен подбором дефолтов:
    # отрицательный greenhouse_forcing_w_m2 + повышенные albedo/cloudiness
    # + усиленный транспорт (компенсация баланса; все параметры конфигурируемы).
    gravity_m_s2: float = 9.80665
    ocean_albedo: float = 0.35
    land_albedo: float = 0.40  # суша без снега
    ice_albedo: float = 0.45
    cloudiness_default: float = 0.5  # первый проход albedo; дальше moisture пересчитывает
    # Меридиональный перенос (Budyko D, W/(m2*K)) и OLR-чувствительность B (W/(m2*K)).
    transport_d_w_m2_k: float = 3.0
    transport_b_w_m2_k: float = 2.09
    p0_hpa: float = 1013.25
    # Парниковый форсинг F_gh, W/m^2 (добавляется в RHS баланса). 0.0 = нет.
    # Дефолт -750 W/m^2 подобран для Earth-like экватора при S0=8710.4 W/m^2.
    greenhouse_forcing_w_m2: float = -750.0

    # Ширина подводной окраины: шельф и материковый склон вместе.
    shelf_width_deg: float = 1.2
    # Профиль шельфа: плоская полка шириной shelf_width_deg, затем материковый
    # склон до shelf_slope_width_ratio ширин. Форма сглажена smoothstep.
    shelf_slope_width_ratio: float = 2.5
    shelf_profile_power: float = 1.0

    # Непрерывность перехода между типами коры и плавность классификации границ.
    # `crust_blend_deg` — ширина полосы смешивания коры, `boundary_blend_mm_yr` —
    # диапазон относительной скорости, в котором тип границы меняется плавно.
    crust_blend_deg: float = 2.0
    boundary_blend_mm_yr: float = 40.0

    # Извилистость границ плит и мелкая деталь берега.
    boundary_noise_deg: float = 1.4
    coast_detail_m: float = 220.0

    # Горы: подъём на единицу скорости сближения и ширина пояса.
    uplift_per_mm_yr: float = 60.0
    # Потолок подъёма. По умолчанию не ограничен: высота гор — следствие масштаба
    # и сходимости, а не константы. Число здесь означает «обрезать хребты».
    max_uplift_m: float | None = None
    belt_width_deg: float = 5.0

    # Океан: жёлоб на субдукции, ось хребта на спрединге, абиссальные холмы.
    trench_depth_m: float = 2500.0
    ridge_axis_m: float = -2500.0
    rift_valley_m: float = 700.0
    abyssal_hills_m: float = 620.0

    # Глубина озёр. По умолчанию без ограничений: уровень озера — это перелив
    # через седловину, и обрезать его значило бы придумывать за рельеф.
    # `lake_depth_max_m` опускает уровень до `дно + предел`,
    # `lake_depth_min_m` отсеивает лужи мельче порога.
    lake_depth_min_m: float | None = None
    lake_depth_max_m: float | None = None

    # Искажение пространства: без него берега повторяют ячейки Вороного.
    warp_amplitude_deg: float = 14.0
    warp_cell_deg: float = 40.0

    # Извилистость границ плит: амплитуда смещения точки выборки. Крупная октава
    # (≈15°) гнёт границу целиком, мелкая (≈4°) даёт заливы и мысы. Действует на
    # кору, пояса и высоты сразу — иначе берег остаётся прямым стыком плит.
    boundary_wiggle_deg: float = 5.0
    # Затухание смещения у полюсов: без него полярная плита-шапка теряет
    # территорию — точки у полюса сносит до 20° в сторону, и ближайшей
    # оказывается соседняя плита. Смещение плавно гаснет к полюсу за
    # `polar_taper_deg`, поэтому шапка остаётся шапкой.
    polar_taper_deg: float = 25.0
    # Затухание деформации у шва ±180°: диффеоморфизм плит/поля обязан быть
    # гладким на сфере, поэтому смещение гаснет к антимеридиану за
    # `warp_seam_deg`, а градиент ограничивается `warp_gradient_limit` (< 1 —
    # гарантия взаимно однозначного отображения).
    warp_seam_deg: float = 45.0
    warp_gradient_limit: float = 0.78
    # Поперечный изгиб общих рёбер плит после деформации многоалгоритмическим
    # стеком шума (fBm + value + perlin + simplex + ridged_simplex + curl +
    # два Gabor; octaves/gain/предел куба — из noise_octaves/noise_gain/
    # max_noise_cells): амплитуда в градусах (доля длины ребра ограничивает её
    # на коротких рёбрах), характерная длина волны и затухание у рамки карты
    # (шов/полюса). Глобальный диффеоморфизм с пределом градиента < 1 даёт
    # лишь слабую невыпуклость на малых плитах; изгиб рёбер кэшируется по
    # общему ребру, поэтому соседние плиты по-прежнему стыкуются точно.
    plate_edge_meander_deg: float = 2.0
    plate_edge_meander_wavelength_deg: float = 8.0
    plate_edge_border_taper_deg: float = 6.0
    # Сколько строк у полюса сводится к среднему по долготе. Полюс — одна
    # точка, поэтому по умолчанию ровно одна строка: размазывание восьми
    # превращало приполярный рельеф в однородное кольцо.
    polar_blend_rows: int = 1

    # Целевой радиус плиты на сфере (угловой). Радиус задаёт размер, форму
    # даёт сферический Вороной: плиты не вырождаются в круги, но и не бывают
    # случайно крошечными.
    plate_radius_min_deg: float = 6.0
    plate_radius_max_deg: float = 24.0
    plate_radius_weight: float = 1.0
    plate_radius_grid: tuple[int, int] = (720, 360)

    # Плиты-шапки: своя кора (суша или вода) и свои высоты, чтобы полюс не
    # наследовал случайный тип коры и не размазывался.
    north_cap_crust: str = "land"
    south_cap_crust: str = "land"
    polar_cap_radius_deg: float = 6.0
    polar_cap_elevation_m: float = 500.0
    polar_cap_depth_m: float = 4200.0

    # ===================== рельеф суши (континентальная кора) =====================
    land_elevation_min_m: float = 600.0
    land_elevation_max_m: float = 1600.0
    land_roughness_m: float = 350.0
    land_plateau_m: float = 1200.0
    land_plateau_scale_deg: float = 18.0
    land_basin_depth_m: float = 900.0
    land_basin_scale_deg: float = 12.0
    land_fault_m: float = 500.0
    land_fault_scale_deg: float = 9.0
    land_fault_sharpness: float = 6.0
    land_mound_m: float = 600.0
    land_mound_scale_deg: float = 4.0
    land_plain_flatness: float = 0.6

    # ===================== рельеф океана (океаническая кора) =====================
    ocean_depth_min_m: float = 3800.0
    ocean_depth_max_m: float = 5600.0
    ocean_thermal_depth_m: float = 2600.0
    ocean_thermal_scale_deg: float = 40.0
    ocean_roughness_m: float = 260.0

    # Мелкая деталь берега: шум, который применяется к высоте только рядом с
    # уровнем моря (окно `coast_noise_window_m`). Даёт бухты, косы и острова.
    coast_roughness_m: float = 700.0
    coast_noise_window_m: float = 500.0

    # ===================== константы, вынесенные из кода =====================
    # Раньше они были зашиты в модулях: база высот по типу коры, масштабы шума,
    # раскладка плит, подбор уровня моря, гидрология, упрощение векторов,
    # размеры текстур и настройки глобуса. Теперь всё это — поля параметров,
    # поэтому меняется через `--set ИМЯ=ЗНАЧЕНИЕ` и попадает в отчёт.

    # База высот по типу коры: грубая замена изостазии.
    base_continental_m: float = 300.0
    base_oceanic_m: float = -4500.0
    base_mixed_m: float = -1200.0
    shelf_level_m: float = -250.0
    transform_ridge_m: float = 250.0
    # Компенсация занижения сходимости от сглаживания скоростей.
    convergence_scale: float = 3.0

    # Сетка грубых полей (кора, пояса) и масштабы шума в её ячейках.
    fine_grid: tuple[int, int] = (360, 180)
    noise_broad_cells: int = 6
    noise_hills_cells: int = 24
    noise_detail_cells: int = 80
    warp_cells: int = 4
    boundary_noise_cells: int = 12
    wiggle_cells: int = 12
    coast_noise_cells: int = 128
    # Октавы шума и предел размера куба: число ячеек удваивается на октаве,
    # а куб трёхмерный, поэтому 384 ячейки — это уже 56 млн чисел.
    noise_octaves: int = 3
    noise_gain: float = 0.55
    max_noise_cells: int = 128
    # Доля зазора от радиуса дротика при раскладке зёрен плит.
    plate_dart_gap: float = 0.7
    plate_min_gap_divisor: float = 6.0
    cap_min_plates: int = 2

    # Подбор уровня моря под заданную долю суши.
    sea_level_band_m: float = 2000.0
    sea_level_flips: int = 12
    crust_target_bonus: float = 0.10

    # Гидрология и реки.
    planet_radius_km: float = 9556.5
    min_river_area_km2: float = 60_000.0
    river_width_coeff: float = 2.0
    river_depth_coeff: float = 0.05
    river_min_width_m: float = 8.0
    river_min_depth_m: float = 0.4
    river_depth_exponent: float = 0.6
    max_rivers: int = 2000
    lake_min_area_divisor: int = 4000
    max_lakes: int = 120

    # Упрощение векторов (градусы).
    coast_simplify_deg: float = 0.06
    river_simplify_deg: float = 0.03
    outline_tolerance_deg: float = 0.05

    # Глобус: камера, приближение, линии, освещение.
    sphere_distance: float = 3.0
    # Радиус, ближе которого камера не подходит: иначе она входит внутрь шара
    # и показывает изнанку вместо рельефа.
    sphere_min_radius: float = 1.25
    sphere_fov: float = 1.6
    zoom_min: float = 0.7
    zoom_max: float = 4.5
    zoom_sensitivity: float = 0.0012
    line_halo_deg: float = 0.055
    auto_rotate_rad_s: float = 0.21
    rim_power: float = 2.4
    shade_min: float = 0.42
    shade_gain: float = 0.72
    light_dir: tuple[float, float, float] = (-0.55, 0.62, 0.86)

    # Рельеф внутри плит.
    noise_m: float = 900.0
    # Крупный рельеф континентов: без него суша — плоское плато на одной высоте.
    land_relief_m: float = 1400.0

    # Каталог плагинов рельефа (объекты ландшафта). Пустой — без плагинов.
    plugin_dir: str = "plugins"
    # Тектоника во времени [А]: движение плит вперёд на steps шагов по step_my
    # млн лет (Эйлеров поворот), с чекпойнтами и возобновлением с момента.
    tectonic_steps: int = 0
    tectonic_step_my: float = 5.0
    tectonic_resume: str = ""
    tectonic_dir: str = ""
    # Внешние карты: KIND=PATH[:MODE[:MAX_DELTA]] (см. external_maps.py).
    map_specs: list[str] = field(default_factory=list)
    # Типы GPlates как карты: PATH[:MODE[:MAX_DELTA]] (см. litoform_maps.py).
    litoform_specs: list[str] = field(default_factory=list)
    # Переопределения параметров плагинов строками `plugin.<имя>.<ключ>=значение`;
    # собираются из `--set` в CLI.
    plugin_overrides: list = field(default_factory=list)

    # Разрешение расчёта.
    grid: tuple[int, int] = (1440, 720)
    band_step_m: float = 250.0
    # Как рисовать пояса высот: изолиниями (полигоны, вектор) или
    # прямоугольниками ячеек (старое поведение, тяжело и со ступеньками).
    band_geometry: str = "isobands"
    band_range_low_m: float = -10000.0
    band_range_high_m: float = 10000.0
    band_tolerance_deg: float = 0.08
    # Прореживание сетки для изолиний. При шаге 3 (0,75°) изолинии шли
    # отрезками по градусу — при приближении материки выглядели угловатыми.
    # Шаг 1 стоит лишних ~35 секунд, зато граница гладкая на любом зуме.
    band_grid_step: int = 1
    # Предел широты для векторных карт. Дефолт 90.0 — полная сфера
    # [А] (FULLSPHERE-01, 2026-12-07): обрезка по ±85° была вынужденной для
    # архивного MapLibre-превью (Web-Mercator не рисует широты за ±85,0511°),
    # генератор данные не режет — решения по отображению за потребителем.
    # Старое поведение доступно через --set vectorLatClampDeg=85.
    # Дублирование окна 84,5…90° между полярными и глобальными фичами в
    # merged-файлах — существующий механизм merge_polar_into_global
    # (capvector.py), слои решают z-order'ом. Потребитель, рисующий только
    # растровый диск шапки, должен читать limitLatDeg из report.
    vector_lat_clamp_deg: float = 90.0
    # Нахлёст шапки на вектор, градусы. Страница кладёт край диска не на кромку
    # вектора (vector_lat_clamp_deg), а на полосу рельефа ниже на overlap,
    # иначе между диском и последней широтой вектора остаётся волосяной зазор.
    # Текстура поэтому покрывает широты от pole_cap_limit_deg(): её край сшит
    # из той же строки поля, что вектор на этой широте, — цвета на стыке
    # совпадают. Контракт со страницей: край диска =
    # vector_lat_clamp_deg - pole_cap_overlap_deg. Окно векторного диска шапки
    # (capvector.py) от этого зажима не зависит: оно фиксировано 84,5…90°.
    pole_cap_overlap_deg: float = 0.5

    # Hillshade: азимут (от севера против часовой) и зенит источника света.
    # Северо-запад 315° — классическая картографическая подсветка: рельеф читается
    # тенью, а не «наклейкой».
    hillshade_azimuth_deg: float = 315.0
    hillshade_zenith_deg: float = 45.0
    # Векторный шейдинг: число уровней тени, прореживание контурной сетки и
    # сглаживание поля перед контурированием. Сетка 0,75° (шаг 3) даёт гладкие
    # границы и умеренный файл; сглаживание убирает одно-клеточный шум высот,
    # который иначе рвёт верхние уровни на тысячи мелких пятен.
    hillshade_levels: int = 12
    hillshade_vector_grid_step: int = 3
    hillshade_vector_smoothing_cells: int = 2

    # Цвет 3D-глифов: базовый оттенок по ТИПУ поля [А] (§5.1/§5.2
    # OVERLAYS.md). Переопределяется --set glyph_velocity_color=#rrggbb
    # и т.п.; валидация hex — в palette.normalize_palette.
    glyph_velocity_color: str = "#f5a301"
    glyph_wind_color: str = "#46a9fa"
    glyph_current_color: str = "#0077ff"

    def pole_cap_limit_deg(self) -> float:
        """Нижняя широта текстуры шапки: край диска на странице."""
        return self.vector_lat_clamp_deg - self.pole_cap_overlap_deg

    def validate(self) -> None:
        if (self.plates_min is None) != (self.plates_max is None):
            raise ValueError(
                "число плит: задайте оба поля (plates_min и plates_max) или "
                "ни одного — авторежим по сиду")
        if self.plates_min is not None:
            if self.plates_min < 1 or self.plates_max < self.plates_min:
                raise ValueError("число плит: минимум ≥ 1 и не больше максимума")
        if self.plate_points_min < 3 or self.plate_points_max < self.plate_points_min:
            raise ValueError("точек в полигоне: минимум ≥ 3 и не больше максимума")
        if not 0.0 < self.plate_area_spread_min <= self.plate_area_spread_max:
            raise ValueError("разброс площадей задаётся положительным, минимум не больше максимума")
        if self.tectonic_steps < 0:
            raise ValueError("шагов тектоники не может быть отрицательно")
        if self.tectonic_steps > 0 and self.tectonic_step_my <= 0:
            raise ValueError("шаг тектоники (млн лет) должен быть положительным")
        if self.polar_plates not in POLAR_PLATE_MODES:
            raise ValueError(f"полюсные плиты: режим из {sorted(POLAR_PLATE_MODES)}")
        if (self.polar_plates == "must" and self.plates_min is not None
                and self.plates_min < 3):
            raise ValueError("режим must: нужно минимум 3 плиты (две шапки и ещё одна)")
        if not 0.0 < self.land_fraction < 1.0:
            raise ValueError("доля суши должна быть между 0 и 1")
        if self.rotation_period_seconds <= 0:
            raise ValueError("период вращения должен быть положительным")
        # V06/M5: OrbitConfig/seasonal design use obliquity in [0,90].
        if not 0.0 <= self.rotation_axis_tilt_deg <= 90.0:
            raise ValueError("наклон оси задаётся в [0, 90] градусах")
        if not 0.0 <= self.rotation_axis_azimuth_deg <= 360.0:
            raise ValueError("азимут оси задаётся в [0, 360] градусах")
        if not self.star_distance_au > 0.0:
            raise ValueError("удалённость от звезды задаётся положительной, а.е.")
        if not 0.83 <= self.bond_albedo <= 0.86:
            raise ValueError("альбедо Бонда задаётся в [0.83, 0.86] [А]")
        if not self.star_spectral_class.strip():
            raise ValueError("спектральный класс звезды задаётся непустым")
        if not self.star_luminosity_lsun > 0.0:
            raise ValueError("светимость звезды задаётся положительной, L☉")
        if not self.star_teff_k > 0.0:
            raise ValueError("эффективная температура звезды задаётся положительной, К")

        # Климат (D0-1): конфигурируемые параметры.
        if not self.s0_scale > 0.0:
            raise ValueError("s0_scale должен быть > 0")
        if not self.gravity_m_s2 > 0.0:
            raise ValueError("gravity_m_s2 должен быть > 0")
        if not 0.0 <= self.ocean_albedo <= 1.0:
            raise ValueError("ocean_albedo должен быть в [0, 1]")
        if not 0.0 <= self.land_albedo <= 1.0:
            raise ValueError("land_albedo должен быть в [0, 1]")
        if not 0.0 <= self.ice_albedo <= 1.0:
            raise ValueError("ice_albedo должен быть в [0, 1]")
        if not 0.0 <= self.cloudiness_default <= 1.0:
            raise ValueError("cloudiness_default должен быть в [0, 1]")
        if not self.transport_d_w_m2_k > 0.0:
            raise ValueError("transport_d_w_m2_k должен быть > 0")
        if not self.transport_b_w_m2_k > 0.0:
            raise ValueError("transport_b_w_m2_k должен быть > 0")
        if not self.p0_hpa > 0.0:
            raise ValueError("p0_hpa должен быть > 0")
        if not math.isfinite(self.greenhouse_forcing_w_m2):
            raise ValueError("greenhouse_forcing_w_m2 должен быть конечным числом")
        if self.omega_min <= 0 or self.omega_max <= 0:
            raise ValueError("скорости плит задаются по модулю, положительными")
        if self.omega_min > self.omega_max:
            raise ValueError("omega_min больше omega_max")
        if self.omega_explicit:
            if self.plates_min is None or self.plates_min != self.plates_max:
                raise ValueError(
                    "явные скорости требуют точного числа плит: "
                    "задайте plates_min == plates_max"
                )
            if len(self.omega_explicit) != self.plates_max:
                raise ValueError(
                    "явных скоростей должно быть ровно столько же, сколько плит: "
                    f"{len(self.omega_explicit)} против {self.plates_max}"
                )
            if any(value == 0 for value in self.omega_explicit):
                raise ValueError("нулевая скорость плиты недопустима")
        if self.belt_width_deg <= 0 or self.warp_amplitude_deg < 0:
            raise ValueError("ширина пояса должна быть положительной, искажение — неотрицательным")
        if self.boundary_wiggle_deg < 0:
            raise ValueError("извилистость границ задаётся неотрицательной")
        if not 0.0 <= self.polar_taper_deg < 90.0:
            raise ValueError("затухание у полюса задаётся в [0, 90) градусах")
        if not 0.0 <= self.warp_seam_deg <= 180.0:
            raise ValueError("затухание у шва задаётся в [0, 180] градусах")
        if not 0.0 < self.warp_gradient_limit < 1.0:
            raise ValueError("предел градиента деформации задаётся в (0, 1)")
        if self.wiggle_cells < 2 or self.warp_cells < 2:
            raise ValueError("ячеек шума деформации — не меньше 2")
        if self.plate_edge_meander_deg < 0:
            raise ValueError("изгиб рёбер плит задаётся неотрицательным")
        if self.plate_edge_meander_wavelength_deg <= 0:
            raise ValueError("длина волны изгиба рёбер плит должна быть положительной")
        if self.plate_edge_border_taper_deg <= 0:
            raise ValueError("затухание изгиба у рамки карты должно быть положительным")
        if self.coast_roughness_m < 0:
            raise ValueError("шероховатость берега задаётся неотрицательной")
        if self.coast_noise_window_m <= 0:
            raise ValueError("окно шума берега должно быть положительным")
        if self.trench_depth_m < 0 or self.abyssal_hills_m < 0:
            raise ValueError("глубина жёлоба и амплитуда холмов задаются по модулю, положительными")
        if self.ridge_axis_m >= 0:
            raise ValueError("ось срединного хребта задаётся ниже уровня моря, отрицательной")
        if self.uplift_per_mm_yr <= 0:
            raise ValueError("масштаб подъёма задаётся положительным")
        if self.max_uplift_m is not None and self.max_uplift_m <= 0:
            raise ValueError("потолок подъёма задаётся положительным или не задаётся вовсе")
        for name, value in (("lake_depth_min_m", self.lake_depth_min_m),
                            ("lake_depth_max_m", self.lake_depth_max_m)):
            if value is not None and value <= 0:
                raise ValueError(f"{name} задаётся положительным или не задаётся вовсе")
        if (self.lake_depth_min_m is not None and self.lake_depth_max_m is not None
                and self.lake_depth_min_m > self.lake_depth_max_m):
            raise ValueError("минимальная глубина озера больше максимальной")
        if self.grid[0] < 8 or self.grid[1] < 8:
            raise ValueError("сетка мельче 8×8 не даёт рельефа")
        if self.fine_grid[0] < 8 or self.fine_grid[1] < 8:
            raise ValueError("сетка грубых полей мельче 8×8")
        # Нижняя граница — кромка диска шапки (CAP_LIMIT_DEG=84.5): меньший
        # зажим оставил бы щель между глобальным вектором и фиксированным
        # диском шапки (окно 84,5…90°).
        if not 84.5 <= self.vector_lat_clamp_deg <= 90.0:
            raise ValueError(
                "предел широты вектора задаётся в [84.5, 90] градусах: "
                "ниже кромки диска шапки (84.5) остаётся щель")
        if not 0.0 <= self.pole_cap_overlap_deg < self.vector_lat_clamp_deg:
            raise ValueError("нахлёст шапки задаётся в [0, обрезка вектора)")
        if not 0.0 <= self.hillshade_zenith_deg <= 90.0:
            raise ValueError("зенит света hillshade задаётся в [0, 90]")
        if not 2 <= self.hillshade_levels <= 64:
            raise ValueError("уровней векторного hillshade задаётся от 2 до 64")
        if self.hillshade_vector_grid_step < 1:
            raise ValueError("шаг контурной сетки hillshade — не меньше 1")
        if self.hillshade_vector_smoothing_cells < 0:
            raise ValueError("сглаживание hillshade задаётся неотрицательным")
        if self.band_step_m <= 0:
            raise ValueError("шаг поясов должен быть положительным")
        if self.zoom_min <= 0 or self.zoom_max <= self.zoom_min:
            raise ValueError("диапазон приближения задан неверно: 0 < min < max")
        if self.sphere_distance <= 1.0:
            raise ValueError("камера ближе радиуса шара: sphere_distance > 1")
        if self.sphere_fov <= 0 or self.line_halo_deg < 0 or self.zoom_sensitivity < 0:
            raise ValueError("фокус, гало линий и чувствительность зума — неотрицательные")
        if self.plate_dart_gap <= 0 or self.plate_min_gap_divisor <= 0:
            raise ValueError("зазоры раскладки плит задаются положительными")
        if self.noise_octaves < 1 or not 0.0 < self.noise_gain <= 1.0:
            raise ValueError("октавы шума: минимум одна, усиление в (0, 1]")
        if self.max_noise_cells < 2:
            raise ValueError("предел ячеек шума — не меньше 2")
        if self.convergence_scale <= 0:
            raise ValueError("масштаб сходимости задаётся положительным")
        if self.sea_level_band_m <= 0 or self.sea_level_flips < 1:
            raise ValueError("подбор уровня моря: полоса > 0 и хотя бы один проход")
        if self.planet_radius_km <= 0:
            raise ValueError("радиус планеты задаётся положительным")
        if self.min_river_area_km2 <= 0:
            raise ValueError("порог реки > 0 и хотя бы две точки в русле")
        if self.lake_min_area_divisor < 1 or self.max_lakes < 0:
            raise ValueError("озёра: делитель ≥ 1 и число озёр неотрицательное")
        if self.coast_simplify_deg < 0 or self.river_simplify_deg < 0:
            raise ValueError("допуск упрощения векторов задаётся неотрицательным")
        if self.rim_power <= 0 or self.shade_min < 0 or self.shade_gain < 0:
            raise ValueError("освещение: rim_power > 0, остальные — неотрицательные")

        # Орбита/сезоны/лёд (docs/design/orbit-seasons-sea-ice/README.md §4.1-4.2).
        if not math.isfinite(self.orbit_eccentricity) or not (0.0 <= self.orbit_eccentricity < 0.95):
            raise ValueError("orbit_eccentricity задаётся в [0, 0.95) конечным числом")
        if not math.isfinite(self.orbit_perihelion_longitude_deg) or not (0.0 <= self.orbit_perihelion_longitude_deg < 360.0):
            raise ValueError("orbit_perihelion_longitude_deg задаётся в [0, 360) конечным числом")
        if not math.isfinite(self.orbit_period_days) or not (self.orbit_period_days > 0.0):
            raise ValueError("orbit_period_days должен быть > 0 конечным числом")
        if not math.isfinite(self.heat_capacity_ocean_j_m2_k) or not (self.heat_capacity_ocean_j_m2_k > 0.0):
            raise ValueError("heat_capacity_ocean_j_m2_k должен быть > 0 конечным числом")
        if not math.isfinite(self.heat_capacity_land_j_m2_k) or not (self.heat_capacity_land_j_m2_k > 0.0):
            raise ValueError("heat_capacity_land_j_m2_k должен быть > 0 конечным числом")
        if not math.isfinite(self.sea_ice_freeze_temp_c) or not (self.sea_ice_freeze_temp_c < 0.0):
            raise ValueError("sea_ice_freeze_temp_c должен быть < 0 конечным числом")
        if not math.isfinite(self.sea_ice_growth_m_per_day_k) or not (self.sea_ice_growth_m_per_day_k > 0.0):
            raise ValueError("sea_ice_growth_m_per_day_k должен быть > 0 конечным числом")
        if not math.isfinite(self.sea_ice_melt_m_per_day_k) or not (self.sea_ice_melt_m_per_day_k >= 0.0):
            raise ValueError("sea_ice_melt_m_per_day_k должен быть >= 0 конечным числом")
        if not math.isfinite(self.sea_ice_max_thickness_m) or not (self.sea_ice_max_thickness_m > 0.0):
            raise ValueError("sea_ice_max_thickness_m должен быть > 0 конечным числом")
        if not math.isfinite(self.sea_ice_full_fraction_thickness_m) or not (self.sea_ice_full_fraction_thickness_m > 0.0):
            raise ValueError("sea_ice_full_fraction_thickness_m должен быть > 0 конечным числом")
        if not math.isfinite(self.ice_bridge_fraction_threshold) or not (0.0 <= self.ice_bridge_fraction_threshold <= 1.0):
            raise ValueError("ice_bridge_fraction_threshold задаётся в [0, 1] конечным числом")
        if not math.isfinite(self.ice_bridge_thickness_threshold_m) or not (self.ice_bridge_thickness_threshold_m > 0.0):
            raise ValueError("ice_bridge_thickness_threshold_m должен быть > 0 конечным числом")
        if (not isinstance(self.ice_albedo_passes, int) or isinstance(self.ice_albedo_passes, bool)) or self.ice_albedo_passes < 1:
            raise ValueError("ice_albedo_passes должен быть целым >= 1")
        if (not isinstance(self.ice_ocean_passes, int) or isinstance(self.ice_ocean_passes, bool)) or self.ice_ocean_passes < 1:
            raise ValueError("ice_ocean_passes должен быть целым >= 1")

    def omegas(self) -> list[float]:
        """Скорости в °/Myr по модулю; знак назначается генератором."""
        if self.omega_explicit:
            return [abs(value) for value in self.omega_explicit]
        return []

    def set_field(self, name: str, raw: str) -> None:
        """Ставит параметр по имени из строки: `--set имя=значение`.

        Тип берётся из текущего значения поля, поэтому `--set grid=720,360`
        даёт кортеж целых, а `--set coast_roughness_m=350` — число. Неизвестное
        имя — ошибка, а не тихое игнорирование: иначе опечатка в ключе выглядит
        как «параметр не работает».
        """
        import dataclasses

        known = {item.name: item for item in dataclasses.fields(self)}
        if name not in known:
            raise ValueError(f"неизвестный параметр: {name}")
        current = getattr(self, name)
        text = raw.strip()
        if isinstance(current, bool):
            value: object = text.lower() in ("1", "true", "yes", "on", "да")
        elif isinstance(current, (tuple, list)):
            parts = [part for part in text.replace(" ", ",").split(",") if part]
            if not parts:
                raise ValueError(f"{name}: пустой список значений")
            caster = int if isinstance(current[0], int) else float
            value = tuple(caster(part) for part in parts)
            if isinstance(current, list):
                value = list(value)
        elif isinstance(current, int):
            value = int(text)
        elif isinstance(current, float):
            value = float(text)
        elif current is None:
            value = float(text)
        else:
            value = text
        setattr(self, name, value)

    def viewer(self) -> dict:
        """Настройки глобуса для страницы превью."""
        return {
            "distance": self.sphere_distance,
            "minRadius": self.sphere_min_radius,
            "fov": self.sphere_fov,
            "zoomMin": self.zoom_min,
            "zoomMax": self.zoom_max,
            "zoomSensitivity": self.zoom_sensitivity,
            "haloDeg": self.line_halo_deg,
            "autoRotate": self.auto_rotate_rad_s,
            "rimPower": self.rim_power,
            "shadeMin": self.shade_min,
            "shadeGain": self.shade_gain,
            "light": list(self.light_dir),
        }

    def to_dict(self) -> dict:
        return {
            "plates": {
                "min": self.plates_min,
                "max": self.plates_max,
                "mode": "auto" if self.plates_min is None else "explicit",
                "polarPlates": self.polar_plates,
            },
            "platePoints": {
                "min": self.plate_points_min,
                "max": self.plate_points_max,
            },
            "plateAreaSpread": {
                "min": self.plate_area_spread_min,
                "max": self.plate_area_spread_max,
            },
            "omegaDegMy": {
                "min": self.omega_min,
                "max": self.omega_max,
                "explicit": list(self.omega_explicit),
            },
            "landFraction": self.land_fraction,
            "rotation": {
                "periodSeconds": self.rotation_period_seconds,
                "axisTiltDeg": self.rotation_axis_tilt_deg,
                "axisAzimuthDeg": self.rotation_axis_azimuth_deg,
                "retrograde": self.rotation_retrograde,
                "tidalLock": self.rotation_tidal_lock,
                "orbitEccentricity": self.orbit_eccentricity,
                "orbitPerihelionLongitudeDeg": self.orbit_perihelion_longitude_deg,
                "orbitPeriodDays": self.orbit_period_days,
            },
            "star": {
                "distanceAU": self.star_distance_au,
                "bondAlbedo": self.bond_albedo,
                "spectralClass": self.star_spectral_class,
                "luminosityLSun": self.star_luminosity_lsun,
                "teffK": self.star_teff_k,
                "s0Scale": self.s0_scale,
            },
            "climate": {
                "gravityMS2": self.gravity_m_s2,
                "oceanAlbedo": self.ocean_albedo,
                "landAlbedo": self.land_albedo,
                "iceAlbedo": self.ice_albedo,
                "cloudinessDefault": self.cloudiness_default,
                "transportDWm2K": self.transport_d_w_m2_k,
                "transportBWm2K": self.transport_b_w_m2_k,
                "p0HPa": self.p0_hpa,
                "greenhouseForcingWm2": self.greenhouse_forcing_w_m2,
                "heatCapacityOceanJM2K": self.heat_capacity_ocean_j_m2_k,
                "heatCapacityLandJM2K": self.heat_capacity_land_j_m2_k,
                "seaIceEnabled": self.sea_ice_enabled,
                "seaIceFreezeTempC": self.sea_ice_freeze_temp_c,
                "seaIceGrowthMPerDayK": self.sea_ice_growth_m_per_day_k,
                "seaIceMeltMPerDayK": self.sea_ice_melt_m_per_day_k,
                "seaIceMaxThicknessM": self.sea_ice_max_thickness_m,
                "seaIceFullFractionThicknessM": self.sea_ice_full_fraction_thickness_m,
                "iceBridgeEnabled": self.ice_bridge_enabled,
                "iceBridgeFractionThreshold": self.ice_bridge_fraction_threshold,
                "iceBridgeThicknessThresholdM": self.ice_bridge_thickness_threshold_m,
                "iceAlbedoPasses": self.ice_albedo_passes,
                "iceOceanPasses": self.ice_ocean_passes,
            },
            "shelfWidthDeg": self.shelf_width_deg,
            "crustBlendDeg": self.crust_blend_deg,
            "boundaryBlendMmYr": self.boundary_blend_mm_yr,
            "boundaryNoiseDeg": self.boundary_noise_deg,
            "coastDetailM": self.coast_detail_m,
            "mountains": {
                "upliftPerMmYr": self.uplift_per_mm_yr,
                "maxUpliftM": self.max_uplift_m,
                "beltWidthDeg": self.belt_width_deg,
            },
            "ocean": {
                "trenchDepthM": self.trench_depth_m,
                "ridgeAxisM": self.ridge_axis_m,
                "riftValleyM": self.rift_valley_m,
                "abyssalHillsM": self.abyssal_hills_m,
            },
            "lakes": {
                "depthMinM": self.lake_depth_min_m,
                "depthMaxM": self.lake_depth_max_m,
            },
            "warp": {
                "amplitudeDeg": self.warp_amplitude_deg,
                "cellDeg": self.warp_cell_deg,
                "seamDeg": self.warp_seam_deg,
                "gradientLimit": self.warp_gradient_limit,
                "edgeMeanderDeg": self.plate_edge_meander_deg,
                "edgeWavelengthDeg": self.plate_edge_meander_wavelength_deg,
                "edgeBorderTaperDeg": self.plate_edge_border_taper_deg,
            },
            "coast": {
                "wiggleDeg": self.boundary_wiggle_deg,
                "polarTaperDeg": self.polar_taper_deg,
                "roughnessM": self.coast_roughness_m,
                "windowM": self.coast_noise_window_m,
            },
            "land": {
                "elevationM": [self.land_elevation_min_m, self.land_elevation_max_m],
                "reliefM": self.land_relief_m,
                "roughnessM": self.land_roughness_m,
                "plateau": [self.land_plateau_m, self.land_plateau_scale_deg],
                "basin": [self.land_basin_depth_m, self.land_basin_scale_deg],
                "fault": [self.land_fault_m, self.land_fault_scale_deg,
                          self.land_fault_sharpness],
                "mound": [self.land_mound_m, self.land_mound_scale_deg],
                "plainFlatness": self.land_plain_flatness,
            },
            "ocean": {
                "depthM": [self.ocean_depth_min_m, self.ocean_depth_max_m],
                "thermalDepthM": self.ocean_thermal_depth_m,
                "thermalScaleDeg": self.ocean_thermal_scale_deg,
                "roughnessM": self.ocean_roughness_m,
                "hillsM": self.abyssal_hills_m,
            },
            "platesShape": {
                "radiusDeg": [self.plate_radius_min_deg, self.plate_radius_max_deg],
                "radiusWeight": self.plate_radius_weight,
                "grid": list(self.plate_radius_grid),
                "capCrust": [self.north_cap_crust, self.south_cap_crust],
                "capRadiusDeg": self.polar_cap_radius_deg,
            },
            "noiseM": self.noise_m,
            "landReliefM": self.land_relief_m,
            "pluginDir": self.plugin_dir,
            "grid": list(self.grid),
            "bandStepM": self.band_step_m,
            "bandGeometry": self.band_geometry,
            "bandToleranceDeg": self.band_tolerance_deg,
            "bandGridStep": self.band_grid_step,
            "vectorLatClampDeg": self.vector_lat_clamp_deg,
            "poleCapOverlapDeg": self.pole_cap_overlap_deg,
            "hillshadeAzimuthDeg": self.hillshade_azimuth_deg,
            "hillshadeZenithDeg": self.hillshade_zenith_deg,
            "hillshadeLevels": self.hillshade_levels,
            "hillshadeVectorGridStep": self.hillshade_vector_grid_step,
            "hillshadeVectorSmoothingCells": self.hillshade_vector_smoothing_cells,
            "crustBaseM": {
                "continental": self.base_continental_m,
                "oceanic": self.base_oceanic_m,
                "mixed": self.base_mixed_m,
                "shelf": self.shelf_level_m,
                "transformRidge": self.transform_ridge_m,
                "convergenceScale": self.convergence_scale,
            },
            "fineGrid": list(self.fine_grid),
            "noiseCells": {
                "broad": self.noise_broad_cells,
                "hills": self.noise_hills_cells,
                "detail": self.noise_detail_cells,
                "warp": self.warp_cells,
                "boundary": self.boundary_noise_cells,
                "wiggle": self.wiggle_cells,
                "coast": self.coast_noise_cells,
                "octaves": self.noise_octaves,
                "gain": self.noise_gain,
                "maxCells": self.max_noise_cells,
            },
            "plateLayout": {
                "dartGap": self.plate_dart_gap,
                "minGapDivisor": self.plate_min_gap_divisor,
                "capMinPlates": self.cap_min_plates,
            },
            "seaLevelFit": {
                "bandM": self.sea_level_band_m,
                "flips": self.sea_level_flips,
                "crustBonus": self.crust_target_bonus,
            },
            "hydro": {
                "planetRadiusKm": self.planet_radius_km,
                "minRiverAreaKm2": self.min_river_area_km2,
                "widthCoeff": self.river_width_coeff,
                "depthCoeff": self.river_depth_coeff,
                    "minWidthM": self.river_min_width_m,
                "minDepthM": self.river_min_depth_m,
                "depthExponent": self.river_depth_exponent,
                "maxRivers": self.max_rivers,
                "lakeMinAreaDivisor": self.lake_min_area_divisor,
                "maxLakes": self.max_lakes,
            },
            "vectors": {
                "coastSimplifyDeg": self.coast_simplify_deg,
                "riverSimplifyDeg": self.river_simplify_deg,
                "outlineToleranceDeg": self.outline_tolerance_deg,
            },
            "viewer": self.viewer(),
        }
