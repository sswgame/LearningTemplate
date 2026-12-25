"""
Scripts/packaging — 패키징 명령(build-package · server-image · vscode-extension)과 팩 파일 도구.

이 파일이 폴더를 정규 패키지로 만든다. 없으면 이름 공간 패키지라 `sys.path` 차례와 상관없이 같은 이름의 정규 패키지가 이긴다 — PyPI `packaging` 은
Debian · Ubuntu 에 `python3-packaging` 으로 깔려 있어 `from packaging.pack_files import …` 가 `ModuleNotFoundError` 로 졌다(Linux 빌드의 require-content-modules).
아무 이름도 다시 내보내지 않는다.
"""

from __future__ import annotations
