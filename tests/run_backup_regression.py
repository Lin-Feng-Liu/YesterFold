"""Compile and run synthetic C++ regression checks in an isolated directory."""
import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run():
    with tempfile.TemporaryDirectory(prefix="yesterfold-regression-") as directory:
        work = Path(directory)
        library = work / "backup_regression.dll"
        sources = [ROOT / "tests/backup_regression.cpp"]
        sources += [ROOT / "src" / name for name in (
            "crypto.cpp", "diary_store.cpp", "page_auth.cpp", "page_status.cpp", "ui_render.cpp")]
        sources += list((ROOT / "src/backup").glob("*.cpp"))
        sources += list((ROOT / "src/backup/github_backup").glob("*.cpp"))
        dependencies = ROOT.parent / "MiMaKu_Code"
        subprocess.run([
            "g++", "-std=c++17", "-O2", "-shared", "-static", "-static-libgcc", "-static-libstdc++",
            "-o", str(library), *map(str, sources),
            "-I", str(dependencies / "include"), "-I", str(dependencies / "lib"),
            "-L", str(dependencies / "lib"), "-lsodium", "-lws2_32", "-lwinhttp", "-ladvapi32",
        ], check=True)
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        result = subprocess.run(
            [sys.executable, str(Path(__file__).resolve()), "--worker", str(library)],
            cwd=work, creationflags=subprocess.CREATE_NEW_CONSOLE, startupinfo=startup,
            capture_output=True, text=True, encoding="utf-8", timeout=180)
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        return result.returncode


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--worker":
        lib = ctypes.CDLL(sys.argv[2])
        lib.runBackupRegressionTests.restype = ctypes.c_char_p
        report = lib.runBackupRegressionTests().decode("utf-8")
        print(report, end="", flush=True)
        sys.exit(0 if "ALL TESTS PASSED" in report else 1)
    sys.exit(run())
