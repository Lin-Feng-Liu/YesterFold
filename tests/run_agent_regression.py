"""Run only in an isolated temporary workspace, never against the user's diary."""
from concurrent.futures import ThreadPoolExecutor
import ctypes
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def check_application(work, post):
    """Drive the shipping program in our private console, with only synthetic data."""
    from ctypes import wintypes
    from run_editor_regression import console_api, InputRecord, key, text_events, enter
    api = console_api()
    api.ReadConsoleOutputCharacterW.argtypes = [
        wintypes.HANDLE, wintypes.LPWSTR, wintypes.DWORD, wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD)]
    shutil.copyfile(work / "data/synthetic.enc", work / "data/diary.enc")
    inp = api.CreateFileW("CONIN$", 0xC0000000, 3, None, 3, 0, None)
    out = api.CreateFileW("CONOUT$", 0xC0000000, 3, None, 3, 0, None)

    def send(events):
        written = wintypes.DWORD()
        batch = (InputRecord * len(events))(*events)
        assert api.WriteConsoleInputW(inp, batch, len(events), ctypes.byref(written))
        assert written.value == len(events)

    def screen():
        chars, n = ctypes.create_unicode_buffer(160 * 80), wintypes.DWORD()
        assert api.ReadConsoleOutputCharacterW(out, chars, len(chars), 0, ctypes.byref(n))
        return chars[:n.value]

    def wait_for(label):
        until = time.monotonic() + 12
        while time.monotonic() < until:
            time.sleep(0.08)
            if label in screen():
                return
        raise AssertionError("missing application screen: " + label)

    api.FlushConsoleInputBuffer(inp)
    with open("CONIN$", "rb", buffering=0) as stdin, open("CONOUT$", "wb", buffering=0) as stdout:
        app = subprocess.Popen([str(work / "YesterFold.exe")], cwd=work, stdin=stdin,
                               stdout=stdout, stderr=stdout)
        try:
            wait_for("AWAITING_CREDENTIAL")
            send(text_events("test-changed") + enter())
            wait_for("AWAITING_COMMAND")
            post(b"synthetic-idle-merge")
            until = time.monotonic() + 12
            while list((work / "data/agent").glob("*.letter")):
                assert time.monotonic() < until, "idle merge timed out"
                time.sleep(0.1)
            for shortcut, label in [("2", "synthetic-idle-merge"), ("3", "DATE.SELECTOR"),
                                    ("4", "TRANSFER.NODE"), ("6", "COUNTER.NODE"), ("8", "AGENT.LOG")]:
                send(key(ord(shortcut), shortcut))
                wait_for(label)
                if shortcut == "8":
                    original = (work / "data/agent/recipient.pub").read_bytes()
                    for enabled in (False, True):
                        send(key(ord("O"), "o") + key(0x26) + enter())
                        until = time.monotonic() + 10
                        while (work / "data/agent/recipient.pub").exists() != enabled:
                            assert time.monotonic() < until, "toggle public key"
                            time.sleep(0.1)
                        wait_for("AGENT LOG READY")
                    assert (work / "data/agent/recipient.pub").read_bytes() != original
                send(key(0x1b, "\x1b"))
                wait_for("AWAITING_COMMAND")
            send(key(ord("9"), "9"))
            assert app.wait(timeout=8) == 0
            print("PASS real login, idle merge, archive, date, transfer, counter, management and exit")
        except Exception:
            print("Synthetic console:", " ".join(screen().encode("ascii", "ignore").decode().split())[-1600:])
            raise
        finally:
            if app.poll() is None:
                app.kill()
                app.wait()
            api.CloseHandle(inp)
            api.CloseHandle(out)


def worker():
    work = Path.cwd().resolve()
    assert work.parent == ROOT / "tests" and work.name.startswith("agent-test-")
    assert not (work / "data").exists()
    library = ctypes.CDLL(str(work / "checks.dll"))
    library.agentTests.restype = ctypes.c_char_p

    def checks(initialize):
        report = library.agentTests(initialize).decode("utf-8")
        print(report, end="", flush=True)
        assert "FAIL" not in report

    def post(body, name="六月", options=(), expected="queued"):
        result = subprocess.run(
            [str(work / "YesterFold.exe"), "agent", "append", "--name", name,
             "--source", "Codex", "--stdin", *options], input=body,
            cwd=work / "caller", capture_output=True, timeout=12)
        reply = json.loads(result.stdout)
        assert not result.stderr and reply["status"] == expected, (result, reply)
        assert reply["success"] == (result.returncode == 0) == (expected == "queued")
        assert set(reply) <= {"time", "status", "success"}
        assert "time" not in reply or len(reply["time"]) == 19

    (work / "caller").mkdir()
    post(b"off", expected="disabled")
    checks(1)
    backup = work / "data/backup"
    backup.mkdir(exist_ok=True)
    (backup / "backup_profile.json").write_text(
        json.dumps({"version": 1, "enabled": False, "active_provider": "none", "trigger": "manual"}),
        encoding="utf-8")
    post(b"not allowed", options=("--time", "01:00"), expected="invalid_arguments")
    post(b"not allowed", options=("--date", "2020-03-01"), expected="invalid_arguments")
    post(b"x", name="六月代写", expected="invalid_name")
    post(b" \r\n ", expected="empty")
    post(b"\x1b[2J", expected="invalid_text")
    post(b"nul\0tail", expected="invalid_text")
    post(b"\xff", expected="invalid_text")
    post(("长" * 601).encode(), expected="too_long")
    post(b"ignored", options=("--id", "foo"), expected="invalid_id")
    assert not (work / "caller/data").exists()
    print("PASS rejected overrides, malformed names, blank / invalid text, overlength and controls")
    body = "今天见面。\r\n\r\n第二段\r\n".encode()
    with ThreadPoolExecutor(max_workers=6) as pool:
        tasks = [pool.submit(post, body) for _ in range(3)]
        tasks += [pool.submit(post, "来自肆月".encode(), "肆月"),
                  pool.submit(post, ("长" * 600).encode(), "Pi")]
        tasks += [pool.submit(post, b"idempotent example", "dsh", ("--id", "a" * 32)) for _ in range(2)]
        for task in tasks:
            task.result()
    # Exercise PowerShell's actual UTF-8 pipeline with the same request content.
    sample = subprocess.run(["pwsh", "-NoProfile", "-NonInteractive", "-Command",
                             "[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false); "
                             "$body = [Console]::In.ReadToEnd(); "
                             "$body | & '..\\YesterFold.exe' agent append --name 六月 --source Codex --stdin"],
                            cwd=work / "caller", input=body.rstrip(b"\r\n"), capture_output=True, timeout=12)
    assert sample.returncode == 0 and json.loads(sample.stdout)["status"] == "queued", sample
    inbox = work / "data/agent"
    packets = list(inbox.glob("*.letter"))
    assert len(packets) == 8 and len({p.read_bytes() for p in packets}) == 8
    for p in inbox.iterdir():
        data = p.read_bytes()
        assert all(fragment not in data for fragment in ("今天见面".encode(), "六月".encode(),
                                                        b"idempotent example", b"Codex"))
    assert (inbox / "recipient.pub").stat().st_size == 32
    (inbox / ("0" * 32 + ".letter")).write_bytes(b"broken")
    print("PASS real command, different working directory, concurrent sealed packets and minimal replies")
    checks(0)
    assert not list(inbox.glob("*.letter")) and len(list(inbox.glob("*.bad"))) == 1
    check_application(work, post)
    print("ALL TESTS PASSED")


def run():
    with tempfile.TemporaryDirectory(prefix="agent-test-", dir=ROOT / "tests") as directory:
        work = Path(directory).resolve()
        env = dict(os.environ, TMP=str(work), TEMP=str(work), PYTHONDONTWRITEBYTECODE="1")
        dependencies = ROOT.parent / "MiMaKu_Code"
        sources = [ROOT / "tests/agent_regression.cpp"]
        sources += [ROOT / "src" / name for name in (
            "crypto.cpp", "diary_store.cpp", "diary_format.cpp", "agent_inbox.cpp", "page_agent.cpp",
            "time_utils.cpp", "ui_render.cpp", "page_main.cpp", "activity_log.cpp", "metrics.cpp",
            "backup/save_coordinator.cpp", "backup/backup_coordinator.cpp", "backup/backup_profile_store.cpp")]
        subprocess.run(["g++", "-std=c++17", "-O0", "-shared", "-static", "-static-libgcc",
                        "-static-libstdc++", "-o", str(work / "checks.dll"), *map(str, sources),
                        "-I", str(dependencies / "include"), "-I", str(dependencies / "lib"),
                        "-L", str(dependencies / "lib"), "-lsodium"],
                       env=env, cwd=work, check=True, timeout=150)
        # Run a byte-for-byte copy with the same executable name. Its data directory is disposable.
        shutil.copyfile(ROOT / "YesterFold.exe", work / "YesterFold.exe")
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        completed = subprocess.run([sys.executable, "-B", str(Path(__file__).resolve()), "--worker"],
                                   creationflags=subprocess.CREATE_NEW_CONSOLE, startupinfo=startup,
                                   capture_output=True, text=True, cwd=work, env=env, timeout=90)
        print(completed.stdout, end="")
        print(completed.stderr, end="", file=sys.stderr)
        return completed.returncode


if __name__ == "__main__":
    if sys.argv[1:] == ["--worker"]:
        worker()
    else:
        sys.exit(run())
