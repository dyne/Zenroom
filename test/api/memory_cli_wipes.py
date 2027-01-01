#!/usr/bin/env python3
"""Verify retirement using instrumented copies of the production launchers."""
import base64
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile


cli, protocol = sys.argv[1:]
script = b"Given I have a 'string' named 'payload'\nThen print 'payload'"
payload = b'{"payload":"synthetic"}'


def launch(args, request=None):
    child = subprocess.run(args, input=request, capture_output=True, check=False)
    wipes = [(owner.decode(), int(length)) for owner, length in re.findall(
        rb"^memory retirement: (\w+) (\d+) bytes$", child.stderr, re.MULTILINE)]
    return child, wipes


with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    contract = directory / "contract.zen"
    data = directory / "input.json"
    contract.write_bytes(b"#!zenroom\n" + script + b"\n")
    data.write_bytes(payload + b"\n")
    result, observed = launch([cli, "-z", "-a", str(data), str(contract)])
    assert result.returncode == 0 and json.loads(result.stdout) == {"payload": "synthetic"}
    assert sum(owner == "load_file" for owner, _ in observed) == 1
    assert sum(owner == "cli_wipe_inputs" for owner, _ in observed) >= 4
    print("memory retirement: native CLI first line and owned inputs verified")

lines = [b"verbose=0", base64.b64encode(script), b"",
         base64.b64encode(payload), b"", b"", b""]
decoded_capacities = sorted((len(lines[1]) * 3 // 4 + 1, len(lines[3]) * 3 // 4 + 1))


def check_decoded_allocations(observed):
    sizes = [size for owner, size in observed
             if owner == "main" and size in decoded_capacities]
    assert sorted(sizes) == decoded_capacities


result, observed = launch([protocol], b"\n".join(lines))
assert result.returncode == 0 and json.loads(result.stdout) == {"payload": "synthetic"}
assert sum(owner == "read_line" for owner, _ in observed) == 5
check_decoded_allocations(observed)
print("memory retirement: subprocess encoded lines and decoded allocations verified")

lines[-2] = b"not base64!"
result, observed = launch([protocol], b"\n".join(lines))
assert result.returncode != 0 and not result.stdout
assert b"Invalid input base64 encoding" in result.stderr
assert sum(owner == "read_line" for owner, _ in observed) == 5
check_decoded_allocations(observed)
print("memory retirement: subprocess releases earlier inputs on a late reported failure")
