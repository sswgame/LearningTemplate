"""Claude Code 훅의 진입점. `.claude/settings.json` 에 등록한 사건은 모두 이 파일을 부르고, 일은 hook_policy 가 사건 이름으로 갈라 맡는다.

등록은 셸 없는 exec 꼴(`command: python` + `args`)이다. 호출마다 프로세스를 띄우는 값이 판정(1~5 ms)보다 크다: 같은 호출을 번갈아 30 번 잰 최솟값이
Git Bash 를 거치는 셸 꼴 `py -3` 149~172 ms, exec 꼴 `py -3` 80~83 ms, exec 꼴 `python` 44~51 ms, 빈 파이썬 35~38 ms 였다(2026-12-25, 작업자 30 명이 도는 중이라 중앙값은 그 3~8 배).
그래서 저장소의 `py -3` 관례와 달리 PATH 의 `python` 을 바로 띄운다. 그 이름이 파이썬 3 이 아닌 기계에서는 PreToolUse 의 `onFailure: block` 이 도구 호출을 막아 드러낸다.

주 스크립트는 바이트코드 캐시(__pycache__)를 쓰지 않아 호출마다 다시 컴파일한다. hook_policy 를 바로 돌리면 호출마다 14 ms 가 더 든다
(2026-12-12, 60 번 잰 최솟값 62 ms 대 48 ms). 모듈로 들여 캐시를 쓰게 한다. `os.path` 를 쓰는 까닭은 hook_policy 에 있다(pathlib import 가 호출마다 5~6 ms)."""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # -I 는 스크립트 폴더를 sys.path 에 넣지 않는다
import hook_policy  # noqa: E402

sys.exit(hook_policy.main())
