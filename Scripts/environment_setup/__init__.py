"""
Scripts/environment_setup — 도구(LLVM · Ninja · vcpkg · 플랫폼 SDK) 찾기 · 설치와 git 훅 · clangd 컴파일 DB.

이 파일이 폴더를 정규 패키지로 만든다. 없으면 이름 공간 패키지라 다른 `sys.path` 자리의 같은 이름 정규 패키지가 이긴다(`packaging/__init__.py` 머리말).
아무 이름도 다시 내보내지 않는다.
"""

from __future__ import annotations
