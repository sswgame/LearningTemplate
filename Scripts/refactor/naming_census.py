#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/refactor/naming_census.py

`Source` 의 모든 선언 이름(형식 · 열거자 · 별칭 · 함수 · 멤버 · 상수 · 변수 · 매크로)과 파일 · 폴더 이름을 낱말로 쪼개 낱말마다
종류별 이름 수 · 대표 이름 · 대표 파일을 낸다 — 이름 점검을 눈에 띈 것이 아니라 전수로 하려고 쓴다(`walk` · `aim` 이 멤버 · 파일 이름 가운데로 새어 들었다).
쪼개기와 선언 모으기는 `lint/rules/naming_words/naming_words.py` 와 같은 함수다(린트의 `_words` 판정과 같은 낱말을 센다).

`py -3 -m Scripts naming-census --out <폴더> [--only-unknown]`
- `words.tsv`  : 낱말 · 표 분류(a 업계 · b 게임 · scoped 경로 한정 · c 표에 없음) · 이름 수 · 종류별 수 · 바깥 이름 수 · 대표 이름 · 대표 파일
- `words.json` : 낱말 → 이름 → [종류, 첫 파일] (판정 · 개명 목록을 만들 때 읽는다)
- `concepts.tsv`: 개념표(`_concepts`)의 개념 · 고른 낱말 · 동의어 · 동의어가 든 이름 수 · 대표 이름 — 수가 기준선보다 늘면 린트(naming-words 기준선)가 멈춘다
"""

from __future__ import annotations

import argparse
import json
import re
from collections import defaultdict
from pathlib import Path
from typing import Iterable

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from lint.lint_scope import make_whole_scope
from lint.name_collection import DECLARATION_KINDS, is_external_name, iterate_names, split_lower_words, split_words
from lint.rule_tables import read_rule_table


def build_census(list_name: Iterable[tuple[str, str, str]]) -> dict[str, dict[str, tuple[str, str]]]:
    """(종류, 이름, 파일) → 낱말 → 이름 → (종류, 첫 파일)."""
    census: dict[str, dict[str, tuple[str, str]]] = defaultdict(dict)
    for kind, name, path in list_name:
        for word in split_lower_words(name, kind):
            census[word].setdefault(name, (kind, path))
    return census


def count_concepts(census: dict[str, dict[str, tuple[str, str]]], concepts: dict) -> list[tuple[str, str, str, list[str]]]:
    """(개념, 고른 낱말, 동의어, 그 동의어가 든 이름) — 한 낱말 동의어는 그 낱말의 이름, 여러 낱말(`LiveReload`)은 낱말이 이어 나오는 이름.""" # keep-old-name
    map_name_words: dict[str, list[str]] | None = None   # 이름 → 낮춘 낱말. 여러 낱말 동의어가 처음 나올 때 한 번만 쪼갠다(동의어마다 쪼개면 이름 수 × 동의어 수다)
    list_row: list[tuple[str, str, str, list[str]]] = []
    for concept, entry in concepts.items():
        for synonym in entry["synonyms"]:
            words = [word.lower() for word in split_words(synonym)]
            if len(words) == 1:
                names = sorted(census.get(words[0], {}))
            else:
                if map_name_words is None:
                    map_name_words = {name: [word.lower() for word in split_words(name)] for names in census.values() for name in names}
                names = sorted(name for name, lowered in map_name_words.items()
                               if any(lowered[index:index + len(words)] == words for index in range(len(lowered))))
            list_row.append((concept, entry["word"], synonym, names))
    return list_row


def _write_census(out_dir: Path, census: dict[str, dict[str, tuple[str, str]]], table: dict) -> int:
    word_class = {word: "a" for word in table["_words"]["a"]} | {word: "b" for word in table["_words"]["b"]} | {word: "scoped" for word in table["_scopedWords"]}
    externals = [re.compile(pattern) for pattern in table["_externalPatterns"]]
    out_dir.mkdir(parents=True, exist_ok=True)
    lines = ["word\tclass\tnames\t" + "\t".join(DECLARATION_KINDS) + "\texternal\tsamples\tsampleFile"]
    for word in sorted(census, key=lambda key: (-len(census[key]), key)):
        names = census[word]
        per_kind = {kind: 0 for kind in DECLARATION_KINDS}
        for kind, _ in names.values():
            per_kind[kind] += 1
        external = sum(1 for name in names if is_external_name(name, externals))
        samples = sorted(names, key=len)[:4]
        lines.append(f"{word}\t{word_class.get(word, 'c')}\t{len(names)}\t" + "\t".join(str(per_kind[kind]) for kind in DECLARATION_KINDS)
                     + f"\t{external}\t{' '.join(samples)}\t{names[samples[0]][1]}")
    (out_dir / "words.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    data = {word: {name: list(where) for name, where in sorted(names.items())} for word, names in sorted(census.items())}
    (out_dir / "words.json").write_text(json.dumps(data, ensure_ascii=False, indent=0), encoding="utf-8", newline="\n")
    concept_lines = ["concept\tword\tsynonym\tnames\tsamples"] + [f"{concept}\t{word}\t{synonym}\t{len(names)}\t{' '.join(sorted(names, key=len)[:4])}"
                                                                for concept, word, synonym, names in count_concepts(census, table["_concepts"])]
    (out_dir / "concepts.tsv").write_text("\n".join(concept_lines) + "\n", encoding="utf-8", newline="\n")
    return len(census)


class NamingCensusCommand(Command):
    name = "naming-census"
    help = "Source 의 모든 이름(형식 · 함수 · 멤버 · 상수 · 매크로 · 파일 · 폴더)을 낱말로 쪼개 종류별로 · 개념표의 동의어마다 센다(--out <폴더>) — 이름 전수 대조용"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--out", required=True, help="결과 폴더(words.tsv · words.json · concepts.tsv)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        project_root = context.root
        census = build_census(iterate_names(project_root, make_whole_scope(project_root)))
        count = _write_census(Path(args.out), census, read_rule_table(project_root, "naming-words"))
        print(f"[NamingCensus] 낱말 {count}개 → {args.out}")
        return ExitCode.PASSED
