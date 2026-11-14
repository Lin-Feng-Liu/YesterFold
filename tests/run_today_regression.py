"""Run real today flows with synthetic data in a disposable hidden console."""
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run():
    compiler = shutil.which("g++")
    if not compiler:
        raise RuntimeError("The project's existing g++ compiler is required")
    with tempfile.TemporaryDirectory(prefix="today-regression-", dir=ROOT / "tests") as directory:
        work = Path(directory).resolve()
        library = work / "today_regression.dll"
        sources = [ROOT / "tests/today_regression.cpp"]
        sources += [ROOT / "src" / name for name in (
            "diary_editor.cpp", "ui_render.cpp", "page_status.cpp", "time_utils.cpp", "crypto.cpp", "diary_store.cpp")]
        sources += [ROOT / "src/backup" / name for name in (
            "save_coordinator.cpp", "backup_coordinator.cpp", "backup_profile_store.cpp")]
        dependencies = ROOT.parent / "MiMaKu_Code"
        env = os.environ.copy()
        env.update(TMP=str(work), TEMP=str(work), PYTHONDONTWRITEBYTECODE="1")
        subprocess.run([
            compiler, "-std=c++17", "-O0", "-shared", "-static", "-static-libgcc", "-static-libstdc++",
            "-o", str(library), *map(str, sources),
            "-I", str(dependencies / "include"), "-I", str(dependencies / "lib"),
            "-L", str(dependencies / "lib"), "-lsodium",
        ], check=True, env=env, cwd=work, timeout=60)
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        result = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve()), "--worker", str(library)],
            cwd=work, env=env, creationflags=subprocess.CREATE_NEW_CONSOLE, startupinfo=startup,
            capture_output=True, text=True, encoding="utf-8", timeout=60)
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        return result.returncode


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--worker":
        lib = ctypes.CDLL(sys.argv[2])
        lib.runTodayRegressionTests.restype = ctypes.c_char_p
        report = lib.runTodayRegressionTests().decode("utf-8")
        print(report, end="", flush=True)
        sys.exit(0 if "ALL TESTS PASSED" in report else 1)
    sys.exit(run())
