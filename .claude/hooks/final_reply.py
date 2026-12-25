"""턴을 끝내는 마지막 답(Stop)을 표(`HookRules.json` 의 `_reply`)로 본다. 사용자가 되풀이해 고친 말버릇이라 문서로 두면 세션마다 잊는다."""

from __future__ import annotations

import json
import re

# 글자 비율에서 빼는 것: 코드 · 링크 · 경로 · 파일 이름
IGNORED_TEXT = r"(?s)```.*?```|`[^`\n]*`|\[[^\]]*\]\([^)]*\)|https?://\S+|[A-Za-z]:[\\/]\S+|\S+\.(?:h|cpp|py|md|json|cmake|xml|sh)\b"


def _read_last_reply_text(transcript_path: str) -> str:
    """기록(JSONL)에서 글이 있는 마지막 어시스턴트 메시지. 도구 호출만 있는 메시지는 건너뛴다."""
    with open(transcript_path, encoding="utf-8", errors="replace") as stream:
        lines = stream.read().splitlines()
    for line in reversed(lines):
        try:
            entry = json.loads(line)
        except ValueError:
            continue
        if not isinstance(entry, dict) or entry.get("type") != "assistant":
            continue
        content = entry.get("message", {}).get("content", [])
        text = "\n".join(block.get("text", "") for block in content if isinstance(block, dict) and block.get("type") == "text")
        if text.strip():
            return text
    return ""


def find_reply_problems(text: str, rules: dict) -> list:
    problems = [f"'{term}' 는 지어낸 말이다. '{instead}' 로 쓴다" for term, instead in rules["bannedTerms"].items() if term in text]
    hedge = next((phrase for phrase in rules["hedgePhrases"] if phrase in text), None)
    if hedge and rules["hedgeExemptMarker"] not in text:
        problems.append(f"'{hedge}' 로 끝내지 않는다. 도구로 지금 확인해 수 · 위치를 쓴다. 외부 · 사용자 결정이 필요하면 '{rules['hedgeExemptMarker']} <이유>' 를 적는다")
    offer = next((phrase for phrase in rules["offerPhrases"] if phrase in text), None)
    if offer and rules["offerExemptMarker"] not in text:
        problems.append(f"'{offer}' 로 남은 일을 사용자에게 넘기지 않는다. 범위 안의 일은 이 턴에 한다. CLAUDE.md 원칙 3 이 묻게 한 것만 '{rules['offerExemptMarker']} <무엇>' 을 적고 묻는다")
    body = re.sub(IGNORED_TEXT, " ", text)
    hangul, latin = len(re.findall(r"[가-힣]", body)), len(re.findall(r"[A-Za-z]", body))
    if hangul + latin >= rules["minLetters"] and hangul / (hangul + latin) < rules["minHangulRatio"]:
        problems.append(f"답이 한국어가 아니다(한글 {hangul} · 영문 {latin})")
    return problems


def find_stop_refusal(payload: dict, rules: dict) -> dict | None:
    if payload.get("stop_hook_active"):
        return None   # 한 번 막아 다시 쓰는 중이다. 두 번 막으면 끝없이 되풀이한다
    # Stop 때 기록 파일에 마지막 답이 아직 없을 수 있어 입력의 칸을 먼저 본다.
    text = payload.get("last_assistant_message")
    if not isinstance(text, str) or not text.strip():
        text = _read_last_reply_text(str(payload.get("transcript_path", "")))
    problems = find_reply_problems(text, rules)
    return {"decision": "block", "reason": "마지막 답을 다시 쓴다: " + " / ".join(problems)} if problems else None
