import json
from pathlib import Path

import pytest

from zenroom import zencode_exec, zenroom_exec


FIXTURES = Path(__file__).resolve().parents[3] / "test" / "fixtures" / "execution-status.json"
CASES = json.loads(FIXTURES.read_text(encoding="utf-8"))
EXECUTORS = {"lua": zenroom_exec, "zencode": zencode_exec}


def test_shared_fixture_count():
    assert len(CASES) == 10


@pytest.mark.parametrize("case", CASES, ids=[case["name"] for case in CASES])
def test_shared_execution_outcome(case):
    execute = EXECUTORS[case["language"]]
    data = json.dumps(case["data"]) if "data" in case else None
    result = execute(case["script"], conf=case.get("conf"), data=data)
    assert result.returncode == case["status"]
    if result.returncode:
        assert result.output == ""
        assert result.result is None
        assert case["diagnostic"] in result.logs
    else:
        assert result.output == case["stdout"]
        assert "[!]" not in result.logs
    for marker in case.get("forbidden", []):
        assert marker not in result.logs
        assert marker not in result.output


@pytest.mark.parametrize("language", EXECUTORS)
def test_missing_executor(language, tmp_path, monkeypatch):
    monkeypatch.setenv("PATH", str(tmp_path))
    with pytest.raises(FileNotFoundError):
        EXECUTORS[language]("unused")


@pytest.mark.parametrize("language,executable", [
    ("lua", "lua-exec"),
    ("zencode", "zencode-exec"),
])
@pytest.mark.parametrize("status", [0, 7])
def test_executor_closes_input_early(language, executable, status, tmp_path, monkeypatch):
    child = tmp_path / executable
    child.write_text(
        "#!/bin/sh\n"
        "exec 0<&-\n"
        "printf 'discarded output'\n"
        "printf 'safe diagnostic' >&2\n"
        f"exit {status}\n",
        encoding="utf-8",
    )
    child.chmod(0o700)
    monkeypatch.setenv("PATH", str(tmp_path))

    execute = EXECUTORS[language]
    request = "x" * (1 << 20)
    if status == 0:
        with pytest.raises(OSError):
            execute(request)
    else:
        result = execute(request)
        assert result.returncode == status
        assert result.output == ""
        assert result.result is None
        assert result.logs == "safe diagnostic"


@pytest.mark.parametrize("language,script,expected", [
    ("lua", "print('recovered')", "recovered\n"),
    ("zencode", "Given nothing\nThen print the string 'recovered'",
     '{"output":["recovered"]}\n'),
])
def test_result_is_fresh_after_failure(language, script, expected):
    execute = EXECUTORS[language]
    assert execute(script).output == expected
    invalid = next(case for case in CASES
                   if case["language"] == language and case["status"] != 0)
    failed = execute(invalid["script"], conf=invalid.get("conf"))
    assert failed.returncode == invalid["status"]
    assert failed.output == ""
    recovered = execute(script)
    assert recovered.returncode == 0
    assert recovered.output == expected


def test_configuration_accepts_bytes():
    result = zenroom_exec("print('configured')", conf=b"debug=0")
    assert result.returncode == 0
    assert result.output == "configured\n"
