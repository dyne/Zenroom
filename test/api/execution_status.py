#!/usr/bin/env python3
"""Exercise the shared execution cases with native Zenroom entry points."""

import argparse
import atexit
import base64
import ctypes
import json
import os
from pathlib import Path
import subprocess
import tempfile


FIXTURES = Path(__file__).resolve().parents[1] / "fixtures" / "execution-status.json"


def stream_result(root, entry, case, scratch):
    conf = case.get("conf", "")
    script = case["script"]
    data = json.dumps(case["data"]) if "data" in case else ""
    language = case["language"]
    if entry == "cli":
        args = [root / "zenroom"]
        if language == "zencode":
            args.append("-z")
        if conf:
            args.extend(["-c", conf])
        if data:
            path = scratch / "data.json"
            path.write_text(data, encoding="utf-8")
            args.extend(["-a", path])
        request = script.encode()
    else:
        args = [root / (language + "-exec")]
        fields = [base64.b64encode(field.encode()) for field in (script, "", data, "", "")]
        request = b"\n".join([conf.encode(), *fields, b""])
    result = subprocess.run(args, input=request, capture_output=True, timeout=15, check=False)
    return result.returncode, result.stdout, result.stderr


class BufferedExecution:
    def __init__(self, path):
        self.library = ctypes.CDLL(path)
        self.libc = ctypes.CDLL(None)
        self.stdout = ctypes.create_string_buffer(4096)
        self.stderr = ctypes.create_string_buffer(16384)

    def run(self, case, capacity=None, use_stdout_for_script=False):
        api = "zenroom_exec_tobuf" if case["language"] == "lua" else "zencode_exec_tobuf"
        execute = getattr(self.library, api)
        execute.argtypes = [ctypes.c_char_p] * 6 + [
            ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t
        ]
        execute.restype = ctypes.c_int
        conf = case.get("conf", "").encode()
        data = json.dumps(case["data"]).encode() if "data" in case else None
        script = case["script"].encode()
        if use_stdout_for_script:
            self.stdout.value = script
            script = self.stdout
        size = len(self.stdout) if capacity is None else capacity
        # Capture diagnostics produced before the runtime attaches the caller's buffers.
        with tempfile.TemporaryFile() as host_out, tempfile.TemporaryFile() as host_err:
            self.libc.fflush(None)
            saved_stdout, saved_stderr = os.dup(1), os.dup(2)
            try:
                os.dup2(host_out.fileno(), 1)
                os.dup2(host_err.fileno(), 2)
                status = execute(script, conf, None, data, None, None,
                                 self.stdout, size, self.stderr, len(self.stderr))
                self.libc.fflush(None)
            finally:
                os.dup2(saved_stdout, 1)
                os.dup2(saved_stderr, 2)
                os.close(saved_stdout)
                os.close(saved_stderr)
            host_out.seek(0)
            host_err.seek(0)
            assert not host_out.read(), "buffered execution emitted host stdout"
            diagnostics = host_err.read() + self.stderr.value
        if case.get("buffer_stdout") == "" and case["stdout"]:
            assert not any(self.stdout.raw[:len(case["stdout"])]), "failed output bytes remain"
        return status, self.stdout.value, diagnostics


def check(entry, case, result):
    status, stdout, stderr = result
    identity = f"{entry}/{case['name']}"
    expected_output = case.get("buffer_stdout", case["stdout"]) if entry == "buffer" else case["stdout"]
    assert stdout == expected_output.encode(), f"{identity}: unexpected stdout"
    if "diagnostic" in case:
        assert case["diagnostic"].encode() in stderr, f"{identity}: missing diagnostic"
    else:
        assert b"[!]" not in stderr, f"{identity}: unexpected error diagnostic"
    for marker in case.get("forbidden", []):
        assert marker.encode() not in stdout + stderr, f"{identity}: redaction failed"
    expected_status = case.get("buffer_status", case["status"]) if entry == "buffer" else case["status"]
    assert status == expected_status, f"{identity}: expected status {expected_status}, got {status}"
    print(f"PASS {identity} (status {status})")


def check_vm_reuse(library, cases):
    library.zen_init.argtypes = [ctypes.c_char_p] * 3
    library.zen_init.restype = ctypes.c_void_p
    library.zen_exec_lua.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    library.zen_exec_lua.restype = ctypes.c_int
    library.zen_teardown.argtypes = [ctypes.c_void_p]
    library.zen_teardown.restype = None

    vm = library.zen_init(None, None, None)
    assert vm, "reused VM failed to initialize"
    try:
        for name, script, expected in (
            ("initial-success", cases["lua-empty-output"]["script"], 0),
            ("distinct-failure", "exitcode(7)\nerror('private-runtime-marker')", 7),
            ("generic-failure", "error('private-runtime-marker')", 1),
            ("success-after-failures", cases["lua-empty-output"]["script"], 0),
        ):
            status = library.zen_exec_lua(vm, script.encode())
            assert status == expected, f"reused VM/{name}: expected status {expected}, got {status}"
            print(f"PASS reused VM/{name} (status {status})")
    finally:
        library.zen_teardown(vm)


def check_unavailable(scratch):
    for program in ("zenroom", "lua-exec", "zencode-exec"):
        try:
            subprocess.run([scratch / program], capture_output=True, timeout=15, check=False)
        except FileNotFoundError:
            print(f"PASS unavailable/{program} (launch failed before a child status)")
        else:
            raise AssertionError(f"unavailable/{program}: unexpectedly started")
    try:
        BufferedExecution(scratch / "libzenroom.so")
    except OSError:
        print("PASS unavailable/libzenroom.so (load failed before a VM status)")
    else:
        raise AssertionError("unavailable/libzenroom.so: unexpectedly loaded")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--asan-host", action="store_true", help="Python started with the ASan runtime")
    control = parser.add_mutually_exclusive_group()
    control.add_argument("--ignore-status", dest="forced_status", action="store_const", const=0)
    control.add_argument("--flatten-status", dest="forced_status", action="store_const", const=1)
    args = parser.parse_args()
    if args.asan_host:
        # The CLI and executors already link their own sanitizer runtimes.
        os.environ.pop("LD_PRELOAD")
        # Check after the test releases its objects, before Python tears down.
        check_leaks = ctypes.CDLL(None).__lsan_do_leak_check
        check_leaks.restype = None
        atexit.register(check_leaks)
    cases = {case["name"]: case for case in json.loads(FIXTURES.read_text(encoding="utf-8"))}
    root = args.root.resolve()
    with tempfile.TemporaryDirectory() as directory:
        scratch = Path(directory)
        if args.forced_status is not None:
            name = "lua-output-before-error" if args.forced_status == 0 else "lua-distinct-exit-code"
            case = cases[name]
            _, stdout, stderr = stream_result(root, "executor", case, scratch)
            check("executor", case, (args.forced_status, stdout, stderr))
            return
        buffer = BufferedExecution(root / "libzenroom.so")
        for case in cases.values():
            for entry in ("cli", "executor"):
                check(entry, case, stream_result(root, entry, case, scratch))
            check("buffer", case, buffer.run(case))
        # Reuse the same destination across success, an early failure and an empty success.
        for name in ("lua-output", "lua-invalid-config", "lua-empty-output"):
            repeated = dict(cases[name], name=f"repeat-{name}")
            check("buffer", repeated, buffer.run(repeated))
        shared = dict(cases["lua-output"], name="lua-shared-script-and-buffer")
        check("buffer", shared, buffer.run(shared, use_stdout_for_script=True))
        for name, language, script, diagnostic, capacity in (
            ("lua-print", "lua", "print('too long')", "No space left in output buffer", 4),
            ("lua-write", "lua", "io.write('too long')", "No space left in output buffer", 4),
            ("lua-newline", "lua", "print()", "No space left in output buffer", 1),
            ("zencode", "zencode", "Given nothing\nThen print the string 'too long'",
             "Zencode runtime error", 4),
        ):
            small = dict(name=f"{name}-small-buffer", language=language, script=script,
                         status=1, stdout="", diagnostic=diagnostic)
            check("buffer", small, buffer.run(small, capacity=capacity))
        check_vm_reuse(buffer.library, cases)
        check_unavailable(scratch)


if __name__ == "__main__":
    main()
