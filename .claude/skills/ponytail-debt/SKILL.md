---
name: ponytail-debt
description: 코드의 `shortcut:` 주석을 모아 미룬 일 목록을 만들고, 올릴 때가 된 것과 조건이 없는 것을 가린다. 묶음 push 전에 쓴다.
---

# ponytail-debt

Grep 도구로 `shortcut:` 을 찾는다(`Source` · `Test` · `Scripts` · `cmake`). 묶음 끝에는 `git diff <지난 push>..HEAD` 에 새로 들어온 것을 먼저 본다.

주석 하나마다 `파일:줄 — 줄인 것. 한계: … 올릴 때: …` 한 줄.

- 올릴 조건이 없으면 `조건 없음` 으로 표시하고 조건을 적거나 지금 고친다.
- 조건이 이미 맞으면 미루지 않고 작업자에게 맡긴다.
- 끝 줄: `표시 N 개, 조건 없음 M 개, 지금 올릴 것 K 개`.
