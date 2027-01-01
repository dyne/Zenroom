from typing import Any, Optional, Union

class ZenResult:
    output: str
    logs: str
    returncode: int
    result: Any

    def __init__(self, output: str, logs: str, returncode: int = 0) -> None: ...

def zenroom_exec(
    script: str,
    conf: Optional[Union[str, bytes]] = None,
    keys: Optional[str] = None,
    data: Optional[str] = None,
    extra: Optional[str] = None,
    context: Optional[str] = None,
) -> ZenResult: ...

def zencode_exec(
    script: str,
    conf: Optional[Union[str, bytes]] = None,
    keys: Optional[str] = None,
    data: Optional[str] = None,
    extra: Optional[str] = None,
    context: Optional[str] = None,
) -> ZenResult: ...
