"""
Scripts/verify — 묶음 검증(preflight) · Linux 검증과 그 기록.

이 파일이 폴더를 정규 패키지로 만든다. 없으면 이름 공간 패키지라 다른 `sys.path` 자리의 같은 이름 정규 패키지가 이긴다(`packaging/__init__.py` 머리말).
아무 이름도 다시 내보내지 않는다.
"""

from __future__ import annotations
