"""돌고 있는 Linux 검증 실행을 찾아 끝낸다(`linux-verify stop`)."""

from __future__ import annotations

import os
import pathlib
import re
import signal

from common.condition_wait import wait_until
from common.time_limits import read_script_time_limit
from verify.platform.linux_run import RELEASE

def is_run_command(command: str) -> bool:
    """명령줄(`/proc/<pid>/cmdline` 의 \\0 을 빈칸으로 바꾼 것)이 이 도구가 띄운 실행인가. 조율자는 `python3 <저장소>/Scripts linux-verify …` 라 파일 이름(linux_verify.py)이 없다."""
    return ('linux_verify.py' in command or ' linux-verify ' in f' {command} ' or 'Xvfb.p' in command or f'{RELEASE}/Bin/' in command
            or re.match(r'\./(App|Server) ', command) is not None)


def _list_own_parents() -> set[int]:
    """이 프로세스와 그 조상의 pid — stop 을 띄운 셸 · 조율자 줄을 품은 부모를 끝내지 않게 뺀다."""
    own = set()
    pid = os.getpid()
    while pid > 1 and pid not in own:
        own.add(pid)
        try:
            pid = int(pathlib.Path(f'/proc/{pid}/stat').read_text(encoding='utf-8', errors='replace').rsplit(')', 1)[1].split()[1])
        except (OSError, ValueError, IndexError):
            break
    return own


def _find_run_processes() -> list[int]:
    """이 도구가 띄운 프로세스의 pid 입니다. 명령줄을 직접 읽는다 - `pkill -f` 는 그 문구를 품은 자기 셸까지 끝낸다."""
    own = _list_own_parents()
    found = []
    for name in os.listdir('/proc'):
        if not name.isdigit() or int(name) in own:
            continue
        try:
            command = pathlib.Path(f'/proc/{name}/cmdline').read_bytes().replace(b'\0', b' ').decode(errors='replace')
        except OSError:
            continue
        if is_run_command(command):
            found.append(int(name))
    return found


def stop_runs() -> int:
    """돌고 있는 실행을 끝낸다. SIGTERM 을 받은 실행은 Xvfb 를 닫지 못하므로 함께 끝낸다."""
    for sig in (signal.SIGTERM, signal.SIGKILL):
        for pid in _find_run_processes():
            try:
                os.kill(pid, sig)
            except OSError:
                pass  # 그 사이 끝났다
        # 신호를 받은 프로세스가 /proc 에서 사라지면 다음으로 간다. 시한을 넘기면 남은 것에 다음 신호를 보낸다.
        if wait_until(lambda: not _find_run_processes(), read_script_time_limit('_linuxStopSeconds')):
            break
    left = _find_run_processes()
    print('남은 프로세스:', left if left else '없음')
    return 1 if left else 0
