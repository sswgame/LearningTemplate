"""Agent 호출이 작업 종류 표(`HookRules.json` 의 `_agentPrompt`)에 맞는지 본다. 고르는 법은 스킬 agent-dispatch 에 있다."""

from __future__ import annotations

import re

KIND_PATTERN = r"작업 종류:\s*([a-z-]+)"
TABLE_NAME = ".claude/hooks/HookRules.json _agentPrompt"


def _is_any_matched(patterns: list, text: str) -> bool:
    return any(re.search(pattern, text) for pattern in patterns)


def _list_missing(items: list, prompt: str) -> list:
    return [item["name"] for item in items if not _is_any_matched(item["anyOf"], prompt)]


def find_agent_prompt_refusal(tool_input: dict, rules: dict, editor_types: list) -> str | None:
    """거절 사유. 통과면 None 이다. @p editor_types 는 작업 규칙을 주입받는 에이전트다."""
    refused = rules["refusedIsolation"].get(tool_input.get("isolation", ""))
    if refused:
        return refused
    subagent_type = tool_input.get("subagent_type") or "general-purpose"
    if subagent_type == "fork":
        return None   # 부모의 모델 · effort · 지시를 그대로 잇는다
    prompt = str(tool_input.get("prompt", ""))
    match = re.search(KIND_PATTERN, prompt)
    kind = rules["kinds"].get(match.group(1)) if match else None
    if kind is None:
        return "지시문에 `작업 종류: <키>` 가 없거나 표에 없는 키다. 키: " + " · ".join(rules["kinds"]) + " (스킬 agent-dispatch 로 고른다)."
    name = match.group(1)
    grade = f"{tool_input.get('model')} {tool_input.get('effort')}"
    wrong = []
    if subagent_type not in kind["subagentTypes"]:
        wrong.append(f"subagent_type {subagent_type} → {' | '.join(kind['subagentTypes'])}")
    if grade not in kind["grades"]:
        wrong.append(f"model · effort {grade} → {' | '.join(kind['grades'])} (맨 앞이 기본값)")
    if wrong:
        return f"작업 종류 {name} 에 맞지 않는 호출: " + ", ".join(wrong) + f" ({TABLE_NAME}.kinds)."
    unmet = _list_missing([item for item in kind.get("evidence", []) if grade in item["grades"]], prompt)
    if unmet:
        return f"작업 종류 {name} 를 {grade} 로 띄우려면 지시문에 있어야 한다: " + " · ".join(unmet) + f". 아니면 기본값 {kind['grades'][0]} 으로 띄운다({TABLE_NAME}.kinds)."
    if not kind["edits"]:
        return None
    if subagent_type not in editor_types:
        return f"작업 종류 {name} 는 코드를 고친다. 작업 규칙을 주입받는 에이전트({' | '.join(editor_types)})로만 띄운다."
    missing = _list_missing(rules["required"] + kind.get("required", []), prompt)
    if missing:
        return "작업자 지시문에 빠진 것: " + " · ".join(missing) + f" ({TABLE_NAME})."
    forbidden = [item["name"] for item in rules["forbidden"] if _is_any_matched(item["anyOf"], prompt) and not _is_any_matched(item["unlessAnyOf"], prompt)]
    if forbidden:
        return "작업자 지시문에 넣으면 안 되는 것: " + " · ".join(forbidden) + f" ({TABLE_NAME}.forbidden)."
    return None
