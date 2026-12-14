"""Единый прогон автотестов репозитория (Python-часть).

Запускает каждый тестовый файл отдельным процессом (тесты написаны как
самостоятельные скрипты), собирает результаты и печатает сводку.

Использование:
    python tools/run_tests.py                 # все быстрые тесты world-sim
    python tools/run_tests.py --include planet-gen
    python tools/run_tests.py --only map_l1_l3 delta_import
    python tools/run_tests.py --with-slow     # включает gated медленные E2E

Коды возврата: 0 — все прошли или пропущены по gating, 1 — есть провалы.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Консоль Windows по умолчанию cp1251: вывод тестов — UTF-8.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

GROUPS = {
    "world-sim": ROOT / "tools" / "world-sim" / "tests",
    "planet-gen": ROOT / "tools" / "planet-gen" / "tests",
}

# Тесты, которым нужен внешний ресурс: без него они сами печатают skip.
NEEDS_PG = {"test_world_store.py", "test_delta_import.py"}
SLOW = {"test_e2e_real_planetgen_slow.py", "test_real_climate_gen_to_sim_e2e.py"}


def discover(groups: list[str]) -> list[Path]:
    files: list[Path] = []
    for group in groups:
        directory = GROUPS[group]
        if directory.is_dir():
            files.extend(sorted(directory.glob("test_*.py")))
    return files


def _cwd_for(path: Path, groups: list[str]) -> str:
    """planet-gen тесты ждут cwd внутри tools/planet-gen (пакет planetgen)."""
    for group in groups:
        directory = GROUPS[group]
        try:
            path.relative_to(directory)
        except ValueError:
            continue
        return str(directory.parent if group == "planet-gen" else ROOT)
    return str(ROOT)


def run_one(path: Path, timeout: int, cwd: str) -> tuple[str, float, str]:
    started = time.time()
    try:
        env = dict(os.environ)
        extra = str(Path(cwd) / ("planetgen" if Path(cwd).name == "planet-gen" else ""))
        paths = [p for p in [extra, str(Path(cwd)), env.get("PYTHONPATH", "")] if p]
        env["PYTHONPATH"] = os.pathsep.join(paths)
        env["PYTHONIOENCODING"] = "utf-8"
        proc = subprocess.run([sys.executable, str(path)], capture_output=True, text=True,
                              timeout=timeout, cwd=cwd, env=env,
                              encoding="utf-8", errors="replace")
    except subprocess.TimeoutExpired:
        return "timeout", time.time() - started, ""
    elapsed = time.time() - started
    output = (proc.stdout or "") + (proc.stderr or "")
    status = "ok" if proc.returncode == 0 else "FAIL"
    return status, elapsed, output


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Run repository autotests")
    ap.add_argument("--include", action="append", default=None,
                    help="группы: world-sim, planet-gen (по умолчанию world-sim)")
    ap.add_argument("--only", nargs="*", default=None,
                    help="подстроки имён файлов для выборочного прогона")
    ap.add_argument("--with-slow", action="store_true", help="включая медленные E2E")
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args(argv)

    groups = args.include or ["world-sim"]
    files = discover(groups)
    if args.only:
        wanted = [w for w in args.only]
        files = [f for f in files if any(w in f.name for w in wanted)]
    if not args.with_slow:
        files = [f for f in files if f.name not in SLOW]

    if not files:
        print("нет тестов под указанные фильтры")
        return 1

    pg = os.environ.get("RIFTFALL_TEST_PG_DSN")
    print(f"тестов: {len(files)}; PostgreSQL DSN: {'задан' if pg else 'не задан'}")
    results = []
    for path in files:
        status, elapsed, output = run_one(path, args.timeout, _cwd_for(path, groups))
        marker = "OK  " if status == "ok" else status.upper().ljust(4)
        print(f"{marker} {path.relative_to(ROOT)}  {elapsed:5.1f}s")
        if status != "ok" or args.verbose:
            tail = "\n".join(output.strip().splitlines()[-12:])
            if tail:
                print("      " + tail.replace("\n", "\n      "))
        results.append((path, status, elapsed))

    failed = [r for r in results if r[1] != "ok"]
    total = sum(r[2] for r in results)
    print(f"\nитог: {len(results) - len(failed)}/{len(results)} прошли за {total:.1f}s")
    if failed:
        print("провалы:")
        for path, status, _ in failed:
            print(f"  - {path.relative_to(ROOT)} ({status})")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
