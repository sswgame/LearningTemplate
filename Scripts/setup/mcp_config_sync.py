"""
Scripts/setup/mcp_config_sync.py

~/.claude.json 의 `projects` 는 같은 폴더를 드라이브 글자 대소문자로 키 둘(`D:/…` · `d:/…`)로 둔다. MCP 를 한쪽에만 등록하면
다른 쪽 창에서는 안 보이거나 지운 서버가 남는다. 두 키의 `mcpServers` 를 합집합으로 맞춘다.

shortcut: 합집합이라 한쪽에서 지운 서버는 다른 키에 남아 되살아난다. 지울 때는 `claude mcp remove` 를 두 키 모두에서 한 뒤 맞춘다.
"""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

from common.config_file import read_json


def _group_key(key: str) -> str:
    """드라이브 글자(`D:`)만 소문자로 줄이고 구분자를 `/` 로 통일한 견줌 키."""
    unified = key.replace("\\", "/")
    return unified[0].lower() + unified[1:] if len(unified) > 1 and unified[1] == ":" else unified


def sync_project_keys(data: dict[str, Any]) -> int:
    """`projects` 의 대소문자만 다른 키끼리 mcpServers 를 합친다. 바뀐 키 수를 돌려준다."""
    projects = data.get("projects")
    if not isinstance(projects, dict):
        return 0
    groups: dict[str, list[str]] = {}
    for key in projects:
        groups.setdefault(_group_key(key), []).append(key)
    changed = 0
    for keys in groups.values():
        if len(keys) < 2:
            continue
        merged: dict[str, Any] = {}
        for key in keys:
            merged.update(projects[key].get("mcpServers") or {})
        for key in keys:
            if (projects[key].get("mcpServers") or {}) != merged:
                projects[key]["mcpServers"] = dict(merged)
                changed += 1
    return changed


def sync_mcp_config(path: Path) -> int:
    """파일을 읽어 맞추고 바뀌었을 때만 쓴다. 바뀐 키 수를 돌려준다."""
    data = read_json(path)
    changed = sync_project_keys(data)
    if changed:
        path.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
    return changed
