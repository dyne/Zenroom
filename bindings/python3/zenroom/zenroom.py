"""Zenroom subprocess bindings."""

import base64
import json
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass


@dataclass
class ZenResult:
    output: str
    logs: str
    returncode: int = 0

    def __post_init__(self):
        try:
            self.result = json.loads(self.output)
        except json.JSONDecodeError:
            self.result = None


def zencode_exec(script, conf=None, keys=None, data=None, extra=None, context=None):
    return _execute("zencode-exec", script, conf, keys, data, extra, context)


def zenroom_exec(script, conf=None, keys=None, data=None, extra=None, context=None):
    return _execute("lua-exec", script, conf, keys, data, extra, context)


def _execute(executable, script, conf, keys, data, extra, context):
    # Keep accepting bytes for callers using the original configuration input.
    config = conf.encode() if isinstance(conf, str) else conf or b""
    fields = [base64.b64encode(value.encode()) if value else b""
              for value in (script, keys, data, extra, context)]
    request = b"\n".join([config, *fields, b""])

    # communicate(input=...) suppresses broken pipes. Own the input pipe so a
    # failed write cannot turn the child's output into a successful result.
    read_fd, write_fd = os.pipe()
    with os.fdopen(read_fd, "rb") as reader, os.fdopen(write_fd, "wb") as writer:
        with subprocess.Popen([executable], stdin=reader, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as process:
            reader.close()
            with ThreadPoolExecutor(max_workers=1) as pool:
                try:
                    sent = pool.submit(_write_request, writer, request)
                    stdout, stderr = process.communicate()
                except BaseException:
                    process.kill()
                    raise
                try:
                    sent.result()
                except OSError:
                    # Preserve the native status and diagnostics when a child
                    # rejects the request before reading the rest of its input.
                    if process.returncode == 0:
                        raise

    output = stdout.decode() if process.returncode == 0 else ""
    return ZenResult(output, stderr.decode(errors="replace"), process.returncode)


def _write_request(writer, request):
    with writer:
        writer.write(request)
