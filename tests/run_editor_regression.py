"""Exercise the real editor in a private console, using synthetic input only.

The application, diary store, encryption and backup modules are never loaded.
Build products and compiler temporary files stay under tests/ and are removed
when the run ends, including on compilation failures and worker timeouts.
"""
import ctypes
from ctypes import wintypes
import hashlib
from pathlib import Path
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
CTRL = 0x0008
SHIFT = 0x0010
ALT = 0x0002
RETURN = 0x0D
ESCAPE = 0x1B
S = 0x53
MARKER = 0x87  # F24: remains queued if the editor returns before the fallback.


class KeyChar(ctypes.Union):
    _fields_ = [("UnicodeChar", wintypes.WCHAR), ("AsciiChar", ctypes.c_char)]


class KeyEvent(ctypes.Structure):
    _fields_ = [("bKeyDown", wintypes.BOOL), ("wRepeatCount", wintypes.WORD),
                ("wVirtualKeyCode", wintypes.WORD), ("wVirtualScanCode", wintypes.WORD),
                ("uChar", KeyChar), ("dwControlKeyState", wintypes.DWORD)]


class EventUnion(ctypes.Union):
    _fields_ = [("KeyEvent", KeyEvent), ("padding", ctypes.c_byte * 16)]


class InputRecord(ctypes.Structure):
    _fields_ = [("EventType", wintypes.WORD), ("Event", EventUnion)]


def key(vk, char="\0", modifiers=0, repeat=1, release=True):
    records = []
    for down in ([True, False] if release else [True]):
        record = InputRecord()
        record.EventType = 1
        event = record.Event.KeyEvent
        event.bKeyDown = down
        event.wRepeatCount = repeat
        event.wVirtualKeyCode = vk
        event.uChar.UnicodeChar = char
        event.dwControlKeyState = modifiers
        records.append(record)
    return records


def text_events(text):
    return [record for char in text for record in key(0, char)]


def enter(modifiers=0):
    return key(RETURN, "\n" if modifiers & CTRL else "\r", modifiers)


def save(modifiers=CTRL):
    return key(S, "\x13", modifiers)


def load_library(path):
    lib = ctypes.CDLL(str(path))
    lib.configureEditorTestConsole.argtypes = [ctypes.c_int, ctypes.c_int]
    lib.configureEditorTestConsole.restype = ctypes.c_bool
    lib.runEditorRegressionCase.argtypes = [ctypes.c_wchar_p, ctypes.c_bool,
                                           ctypes.c_bool, ctypes.POINTER(ctypes.c_int)]
    lib.runEditorRegressionCase.restype = ctypes.c_wchar_p
    lib.runEditorFeatureCase.argtypes = [ctypes.c_wchar_p, ctypes.c_bool,
                                        ctypes.c_bool, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
    lib.runEditorFeatureCase.restype = ctypes.c_wchar_p
    lib.editorHistoryRequestCount.restype = ctypes.c_int
    lib.editorSaveAttemptCount.restype = ctypes.c_int
    return lib


def console_api():
    api = ctypes.WinDLL("kernel32", use_last_error=True)
    api.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                               ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    api.CreateFileW.restype = wintypes.HANDLE
    api.FlushConsoleInputBuffer.argtypes = [wintypes.HANDLE]
    api.WriteConsoleInputW.argtypes = [wintypes.HANDLE, ctypes.POINTER(InputRecord),
                                     wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
    api.ReadConsoleInputW.argtypes = api.WriteConsoleInputW.argtypes
    api.GetNumberOfConsoleInputEvents.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    api.CloseHandle.argtypes = [wintypes.HANDLE]
    return api


def event_tests(library):
    lib = load_library(library)
    api = console_api()
    handle = api.CreateFileW("CONIN$", 0xC0000000, 3, None, 3, 0, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    first = "今天天气真不错"
    second = "中午吃什么呢"
    a = text_events(first)
    b = text_events(second)
    esc = key(ESCAPE, "\x1b")
    held_save = save()[:1] + key(S, "\x13", CTRL, repeat=4, release=False)
    terminal_lf = key(0x11, modifiers=CTRL)[:1] + enter(CTRL) + key(0x11)[1:]
    cases = [
        ("paste with Return events", a + enter() + b, first + "\n" + second),
        ("paste with trailing Return", a + enter() + b + enter(), first + "\n" + second + "\n"),
        ("paste with CRLF", text_events(first + "\r\n" + second), first + "\n" + second),
        ("paste with LF", text_events(first + "\n" + second), first + "\n" + second),
        ("paste with CR", text_events(first + "\r" + second), first + "\n" + second),
        ("blank and trailing lines", text_events(first + "\r\n\r\n" + second + "\r\n\r\n"),
         first + "\n\n" + second + "\n\n"),
        ("consecutive Enter presses", a + enter() + enter() + b, first + "\n\n" + second),
        ("Shift+Enter", a + enter(SHIFT) + b, first + "\n" + second),
        ("Ctrl+Enter", a + enter(CTRL) + b, first + "\n" + second),
        ("consecutive Ctrl+Enter presses", a + enter(CTRL) + enter(CTRL) + b, first + "\n\n" + second),
        ("CRLF with terminal modifier events", a + enter() + terminal_lf + b, first + "\n" + second),
        ("Ctrl+S submits immediately", a + save() + b, first),
        ("right Ctrl+S submits immediately", a + save(0x0004) + b, first),
        ("paste resumes after exit prompt", a + esc + enter() + b, first + "\n" + second),
        ("Escape cancels exit prompt", a + esc + esc + b, first + second),
        ("held Ctrl+S submits immediately", a + held_save + b + save()[1:], first),
        ("plain s is text", a + key(S, "s") + b, first + "s" + second),
        ("Ctrl+Alt+S does not save", a + save(CTRL | ALT) + b, first + second),
        ("edit after exit prompt", a + esc + key(0x08, "\b"), first[:-1]),
        ("insert at cursor", text_events("甲乙") + key(0x25) + text_events("一\r\n二"), "甲一\n二乙"),
        ("raw Ctrl+S submits immediately", a + key(0, "\x13") + b, first),
        ("save exit confirmation", a + esc + save(), first),
    ]
    failures = 0
    checks = 0

    def check(name, events, expected, initial="", confirm_exit=True, live_history=True,
              expected_confirmed=1, size=(120, 40), features=0, expected_edits=None,
              expected_saves=None):
        nonlocal failures, checks
        checks += 1
        if not lib.configureEditorTestConsole(*size):
            raise RuntimeError("Could not configure the private test console")
        api.FlushConsoleInputBuffer(handle)
        # One Ctrl+S must return before the marker is consumed. The second
        # shortcut lets the old two-step implementation return a failing result.
        queued = events + save() + key(MARKER) + save()
        records = (InputRecord * len(queued))(*queued)
        written = wintypes.DWORD()
        if not api.WriteConsoleInputW(handle, records, len(records), ctypes.byref(written)):
            raise ctypes.WinError(ctypes.get_last_error())
        assert written.value == len(records), ("Input records written", written.value, len(records))
        confirmed = ctypes.c_int()
        actual = lib.runEditorFeatureCase(initial, confirm_exit, live_history, features, ctypes.byref(confirmed))
        count = wintypes.DWORD()
        api.GetNumberOfConsoleInputEvents(handle, ctypes.byref(count))
        pending = (InputRecord * count.value)()
        read = wintypes.DWORD()
        if count.value:
            api.ReadConsoleInputW(handle, pending, len(pending), ctypes.byref(read))
        marker_left = any(record.EventType == 1 and record.Event.KeyEvent.wVirtualKeyCode == MARKER
                          for record in pending[:read.value])
        ok = confirmed.value == expected_confirmed and actual == expected and marker_left
        if expected_edits is not None:
            ok = ok and lib.editorHistoryRequestCount() == expected_edits
        if expected_saves is not None:
            ok = ok and lib.editorSaveAttemptCount() == expected_saves
        result = {"test": name, "ok": ok}
        if not ok:
            result.update(actual=actual, expected=expected, confirmed=confirmed.value,
                          save_marker_remaining=marker_left)
            failures += 1
        print(json.dumps(result, ensure_ascii=True), flush=True)

    try:
        for name, events, expected in cases:
            check(name, events, expected)
        check("existing multiline date entry", [], first + "\n" + second,
              initial=first + "\n" + second, confirm_exit=False, live_history=False)
        check("date entry paste", a + enter() + b, first + "\n" + second,
              confirm_exit=False, live_history=False)
        check("cancel empty today", esc, "", expected_confirmed=0)
        check("cancel date edit", a + esc, "", confirm_exit=False, expected_confirmed=0)
        check("compact viewport", a + enter() + b, first + "\n" + second, size=(88, 28))
        check("larger viewport", a + enter() + b, first + "\n" + second, size=(140, 45))
        f2 = key(0x71)
        check("F2 preserves draft and cursor", text_events("甲乙") + key(0x25) + f2 + text_events("一"),
              "甲一乙", features=1, expected_edits=1, size=(88, 28))
        check("F2 suspends parent during nested edit", text_events("甲乙") + key(0x25) + f2 +
              text_events("child") + save() + text_events("一"), "甲一乙", features=9, expected_edits=1)
        check("raw SS3 F2", a + text_events("\x1bOQ") + b, first + second, features=1, expected_edits=1)
        check("raw CSI F2", a + text_events("\x1b[12~") + b, first + second, features=1, expected_edits=1)
        check("F2 disabled for existing callers", a + f2 + b, first + second, expected_edits=0)
        check("save rejection preserves text and cursor", text_events("甲乙") + key(0x25) + save() +
              text_events("一"), "甲一乙", features=2, expected_saves=2)
        check("unchanged edit exits without prompt", esc, "", initial=first, features=4, expected_confirmed=0)
        check("dirty edit discards explicitly", a + esc + key(0x26) + enter(), "",
              features=4, expected_confirmed=0)
        check("dirty edit continues by default", a + esc + enter() + b, first + second, features=4)
        check("dirty edit Esc continues", a + esc + esc + b, first + second, features=4)
        check("dirty edit saves from prompt", a + esc + key(0x26) + key(0x26) + enter(), first, features=4)
        check("typing O after exit prompt remains text", a + esc + text_events("Oops"), first + "Oops", features=1)
    finally:
        api.CloseHandle(handle)
    print(f"Editor event tests: {checks} cases, {failures} failures.", flush=True)
    return 1 if failures else 0


class Coord(ctypes.Structure):
    _fields_ = [("X", ctypes.c_short), ("Y", ctypes.c_short)]


class StartupInfo(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("lpReserved", wintypes.LPWSTR),
                ("lpDesktop", wintypes.LPWSTR), ("lpTitle", wintypes.LPWSTR),
                *[(name, wintypes.DWORD) for name in (
                    "dwX", "dwY", "dwXSize", "dwYSize", "dwXCountChars", "dwYCountChars",
                    "dwFillAttribute", "dwFlags")],
                ("wShowWindow", wintypes.WORD), ("cbReserved2", wintypes.WORD),
                ("lpReserved2", ctypes.c_void_p), ("hStdInput", wintypes.HANDLE),
                ("hStdOutput", wintypes.HANDLE), ("hStdError", wintypes.HANDLE)]


class StartupInfoEx(ctypes.Structure):
    _fields_ = [("StartupInfo", StartupInfo), ("lpAttributeList", ctypes.c_void_p)]


class ProcessInfo(ctypes.Structure):
    _fields_ = [("hProcess", wintypes.HANDLE), ("hThread", wintypes.HANDLE),
                ("dwProcessId", wintypes.DWORD), ("dwThreadId", wintypes.DWORD)]


def stream_worker(library, features=0):
    lib = load_library(library)
    if not lib.configureEditorTestConsole(0, 0):
        raise RuntimeError("Could not attach the isolated pseudoconsole")
    confirmed = ctypes.c_int()
    content = lib.runEditorFeatureCase("", True, True, features, ctypes.byref(confirmed))
    digest = hashlib.sha256(content.encode("utf-8")).hexdigest()
    with open("CONOUT$", "w", encoding="utf-8", buffering=1) as report:
        print(f"\r\nEDITOR_RESULT {confirmed.value} {digest} {lib.editorHistoryRequestCount()}",
              file=report, flush=True)
    return 0


def stream_case(library, name, pasted, expected, resize=False, features=0, expected_edits=0):
    """Pass UTF-8 and control characters through Windows ConPTY, without a clipboard.

    This covers terminal-to-console translation in addition to direct key events.
    It starts only the Python test worker, never the diary application.
    """
    api = console_api()
    api.CreatePipe.argtypes = [ctypes.POINTER(wintypes.HANDLE), ctypes.POINTER(wintypes.HANDLE),
                              ctypes.c_void_p, wintypes.DWORD]
    api.CreatePseudoConsole.argtypes = [Coord, wintypes.HANDLE, wintypes.HANDLE,
                                       wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE)]
    api.CreatePseudoConsole.restype = ctypes.c_long
    api.ResizePseudoConsole.argtypes = [wintypes.HANDLE, Coord]
    api.ResizePseudoConsole.restype = ctypes.c_long
    api.ClosePseudoConsole.argtypes = [wintypes.HANDLE]
    api.ClosePseudoConsole.restype = None
    api.InitializeProcThreadAttributeList.argtypes = [ctypes.c_void_p, wintypes.DWORD,
                                                     wintypes.DWORD, ctypes.POINTER(ctypes.c_size_t)]
    api.UpdateProcThreadAttribute.argtypes = [ctypes.c_void_p, wintypes.DWORD, ctypes.c_size_t,
                                            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                            ctypes.c_void_p]
    api.DeleteProcThreadAttributeList.argtypes = [ctypes.c_void_p]
    api.CreateProcessW.argtypes = [wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p,
                                  ctypes.c_void_p, wintypes.BOOL, wintypes.DWORD, ctypes.c_void_p,
                                  wintypes.LPCWSTR, ctypes.POINTER(StartupInfoEx), ctypes.POINTER(ProcessInfo)]
    api.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    api.WaitForSingleObject.restype = wintypes.DWORD
    api.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    api.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    api.ReadFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                            ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    api.WriteFile.argtypes = api.ReadFile.argtypes

    in_read, in_write, out_read, out_write, console = (wintypes.HANDLE() for _ in range(5))
    process = ProcessInfo()
    attributes = None
    reader = None
    ready = threading.Event()
    output = bytearray()

    def require(ok):
        if not ok:
            raise ctypes.WinError(ctypes.get_last_error())

    def pump_output():
        chunk = ctypes.create_string_buffer(65536)
        count = wintypes.DWORD()
        while api.ReadFile(out_read, chunk, len(chunk), ctypes.byref(count), None) and count.value:
            output.extend(chunk.raw[:count.value])
            if b"INPUT READY" in output:
                ready.set()

    def send(value):
        encoded = value.encode("utf-8")
        written = wintypes.DWORD()
        require(api.WriteFile(in_write, encoded, len(encoded), ctypes.byref(written), None))
        assert written.value == len(encoded)

    try:
        require(api.CreatePipe(ctypes.byref(in_read), ctypes.byref(in_write), None, 0))
        require(api.CreatePipe(ctypes.byref(out_read), ctypes.byref(out_write), None, 0))
        result = api.CreatePseudoConsole(Coord(120, 40), in_read, out_write, 0, ctypes.byref(console))
        if result != 0:
            raise RuntimeError(f"CreatePseudoConsole failed: {result:#x}")
        size = ctypes.c_size_t()
        api.InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(size))
        attributes = ctypes.create_string_buffer(size.value)
        require(api.InitializeProcThreadAttributeList(attributes, 1, 0, ctypes.byref(size)))
        require(api.UpdateProcThreadAttribute(attributes, 0, 0x00020016, console,
                                              ctypes.sizeof(console), None, None))
        startup = StartupInfoEx()
        startup.StartupInfo.cb = ctypes.sizeof(startup)
        startup.StartupInfo.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.StartupInfo.wShowWindow = subprocess.SW_HIDE
        startup.lpAttributeList = ctypes.cast(attributes, ctypes.c_void_p)
        command = ctypes.create_unicode_buffer(subprocess.list2cmdline([
            sys.executable, "-B", str(Path(__file__).resolve()), "--stream", str(library), str(features)]))
        reader = threading.Thread(target=pump_output, daemon=True)
        reader.start()
        require(api.CreateProcessW(None, command, None, None, False, 0x00080000,
                                   None, str(library.parent), ctypes.byref(startup), ctypes.byref(process)))
        if not ready.wait(5):
            raise RuntimeError("Pseudoconsole worker did not become ready")
        send(pasted)
        if api.WaitForSingleObject(process.hProcess, 150) != 0x102:
            raise AssertionError("Pasted text caused the editor to return before Ctrl+S")
        if resize and api.ResizePseudoConsole(console, Coord(100, 34)) != 0:
            raise RuntimeError("Could not resize the pseudoconsole")
        send("\x13")
        if api.WaitForSingleObject(process.hProcess, 10000) != 0:
            raise TimeoutError("One Ctrl+S did not save and finish editing")
        exit_code = wintypes.DWORD()
        require(api.GetExitCodeProcess(process.hProcess, ctypes.byref(exit_code)))
        assert exit_code.value == 0, exit_code.value
    finally:
        if process.hProcess and api.WaitForSingleObject(process.hProcess, 0) == 0x102:
            api.TerminateProcess(process.hProcess, 1)
            api.WaitForSingleObject(process.hProcess, 2000)
        if console:
            api.ClosePseudoConsole(console)
        for handle in (in_read, in_write, out_write):
            if handle:
                api.CloseHandle(handle)
        if reader:
            reader.join(2)
        for handle in (out_read, process.hThread, process.hProcess):
            if handle:
                api.CloseHandle(handle)
        if attributes is not None:
            api.DeleteProcThreadAttributeList(attributes)
    match = re.search(rb"EDITOR_RESULT ([01]) ([0-9a-f]{64}) (\d+)", output)
    expected_digest = hashlib.sha256(expected.encode("utf-8")).hexdigest().encode("ascii")
    if (not match or match.group(1) != b"1" or match.group(2) != expected_digest
            or int(match.group(3)) != expected_edits):
        raise AssertionError((name, "Terminal stream result mismatch", bytes(output[-1500:])))
    print(json.dumps({"test": name, "ok": True}), flush=True)


def run():
    compiler = shutil.which("g++")
    if not compiler:
        raise RuntimeError("The project's existing g++ compiler is required")
    with tempfile.TemporaryDirectory(prefix="editor-regression-", dir=ROOT / "tests") as directory:
        work = Path(directory).resolve()
        if not work.is_relative_to((ROOT / "tests").resolve()):
            raise RuntimeError("Unexpected test output directory")
        library = work / "editor_regression.dll"
        env = os.environ.copy()
        env.update(TMP=str(work), TEMP=str(work), PYTHONDONTWRITEBYTECODE="1")
        subprocess.run([
            compiler, "-std=c++17", "-O0", "-shared", "-static", "-static-libgcc", "-static-libstdc++",
            "-I", str(ROOT / "src"), "-o", str(library), str(ROOT / "tests/editor_regression.cpp"),
            str(ROOT / "src/diary_editor.cpp"), str(ROOT / "src/ui_render.cpp"),
        ], check=True, env=env, cwd=work, timeout=60)
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        result = subprocess.run(
            [sys.executable, str(Path(__file__).resolve()), "--events", str(library)],
            cwd=work, env=env, creationflags=subprocess.CREATE_NEW_CONSOLE, startupinfo=startup,
            capture_output=True, text=True, encoding="utf-8", timeout=30)
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        if result.returncode:
            return result.returncode
        first, second = "今天天气真不错", "中午吃什么呢"
        stream_case(library, "ConPTY CR", first + "\r" + second, first + "\n" + second)
        stream_case(library, "ConPTY LF", first + "\n" + second, first + "\n" + second)
        stream_case(library, "ConPTY CRLF and blank lines", first + "\r\n\r\n" + second + "\r\n",
                    first + "\n\n" + second + "\n")
        stream_case(library, "ConPTY resize during edit", first + "\r" + second,
                    first + "\n" + second, resize=True)
        stream_case(library, "ConPTY SS3 F2", first + "\x1bOQ" + second,
                    first + second, features=1, expected_edits=1)
        stream_case(library, "ConPTY F2 and resize", first + "\x1bOQ" + second,
                    first + second, features=1, expected_edits=1, resize=True)
        print("All editor regression tests passed.")
        return 0


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--events":
        sys.exit(event_tests(Path(sys.argv[2])))
    if len(sys.argv) == 4 and sys.argv[1] == "--stream":
        sys.exit(stream_worker(Path(sys.argv[2]), int(sys.argv[3])))
    sys.exit(run())
