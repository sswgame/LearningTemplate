"""훅 판정 테스트: py -3 .claude/hooks/test_tool_policy.py"""

from __future__ import annotations

import contextlib
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Sequence

HOOK_FOLDER = Path(__file__).resolve().parent
sys.path[:0] = [str(HOOK_FOLDER), str(HOOK_FOLDER.parents[1] / "Scripts")]
import hook_policy  # noqa: E402
import session_state  # noqa: E402
from agent_prompt import find_agent_prompt_refusal  # noqa: E402
from final_reply import find_reply_problems  # noqa: E402
from common.config_file import require_table  # noqa: E402  표 머리 확인은 Scripts 의 한 곳
from common.project_paths import get_project_root  # noqa: E402
from common.verify_config import read_verify_number  # noqa: E402  Verify.json 읽기는 Scripts 의 한 곳

SCRATCH = tempfile.TemporaryDirectory(prefix="swhooktest-", ignore_cleanup_errors=True)
tempfile.tempdir = SCRATCH.name   # 사례의 `mkdtemp` 는 모두 이 아래에 생기고 끝날 때 함께 지워진다. 전에는 실행마다 이름 없는 tmp 폴더가 수십 개 남았다
TABLE = json.loads((HOOK_FOLDER / "HookRules.json").read_text(encoding="utf-8"))
MAIN_TREE = hook_policy.PROJECT_ROOT
WORKTREE = "D:/Projects/Personal/LT-wt/x"


class PolicyTestCase(unittest.TestCase):
    """사례마다 빈 상태 폴더에서 한 문맥의 호출을 판정한다."""

    def setUp(self) -> None:
        self.saved = (hook_policy.STATE_DIR, hook_policy.LOCAL_RULES_PATH)
        folder = Path(tempfile.mkdtemp())
        hook_policy.STATE_DIR = str(folder / "state")   # 훅은 경로를 문자열로 다룬다
        hook_policy.LOCAL_RULES_PATH = str(folder / "HookRules.local.json")
        hook_policy.make_state_dir()   # 훅 프로세스에서는 진입점 `main` 이 만든다

    def tearDown(self) -> None:
        hook_policy.STATE_DIR, hook_policy.LOCAL_RULES_PATH = self.saved

    @staticmethod
    def run_main(payload: dict) -> tuple[int, dict | None]:
        """진입점을 이 프로세스에서 돌린다(바꾼 경로가 자식 프로세스로는 넘어가지 않는다)."""
        saved = (sys.stdin, sys.stdout, sys.stderr)
        sys.stdin = io.TextIOWrapper(io.BytesIO(json.dumps({"session_id": "local", **payload}).encode()), encoding="utf-8")
        sys.stdout, sys.stderr = io.TextIOWrapper(io.BytesIO(), encoding="utf-8"), io.StringIO()
        try:
            code = hook_policy.main()
            written = sys.stdout.buffer.getvalue()
        finally:
            sys.stdin, sys.stdout, sys.stderr = saved
        return code, (json.loads(written) if written else None)

    @staticmethod
    def run_call(tool: str, tool_input: dict, **extra: object) -> dict:
        """훅이 낸 `hookSpecificOutput`. 낼 것이 없으면 빈 dict 다."""
        output = hook_policy.on_pre_tool_use({"hook_event_name": "PreToolUse", "session_id": "t", "cwd": "D:/P", "tool_name": tool, "tool_input": tool_input, **extra})
        return output["hookSpecificOutput"] if output else {}

    def find_refusal(self, tool: str, tool_input: dict, **extra: object) -> str:
        return self.run_call(tool, tool_input, **extra).get("permissionDecisionReason", "")

    def find_shell_refusal(self, command: str, tool: str = "Bash", **extra: object) -> str:
        return self.find_refusal(tool, {"command": command}, **extra)

    def find_advice(self, tool: str, tool_input: dict, **extra: object) -> str:
        return self.run_call(tool, tool_input, **extra).get("additionalContext", "")


class RefusalTest(PolicyTestCase):
    """안전 규칙마다 거절할 호출과 지나갈 호출. 지나갈 쪽에는 2026-11 · 12 월 기록에서 잘못 거절된 꼴을 넣었다."""

    def assert_shell(self, rule: str, refused: Sequence[str | tuple[str, str]], allowed: Sequence[str | tuple[str, str]]) -> None:
        for command in refused:
            tool, command = command if isinstance(command, tuple) else ("Bash", command)
            self.assertIn(f"[도구 정책 {rule}]", self.find_shell_refusal(command, tool, session_id=f"t-{command}"), command)   # 한 번만 거절하는 규칙이 있어 명령마다 새 문맥
        for command in allowed:
            tool, command = command if isinstance(command, tuple) else ("Bash", command)
            self.assertEqual(self.find_shell_refusal(command, tool), "", command)

    def test_git_stash(self) -> None:
        self.assert_shell("no-git-stash",
                          ["git stash", "cd x && git -C D:/P stash pop", ("PowerShell", "git stash push -m a"), "git st\"\"ash", "G=git; $G stash pop", " git stash",
                           "if true; then git stash; fi", "git stash \\\n  drop", "timeout 60 git stash", "codegraph query Foo; git stash"],
                          ["git stash list", "git stash show -p", "git log --grep stash", "git log --grep 'git stash'", "cat > note.txt <<'EOF'\ngit stash\nEOF",
                           "py -3 tool.py --note \"then git stash\" 2>&1 | tail -3", "NOTE='git stash 는 쓰지 않는다'; py -3 tool.py --note \"$NOTE\"", "# git stash\ngit status"])

    def test_git_move(self) -> None:
        self.assert_shell("move-with-tools", ["git mv Source/Engine/A.h Source/Engine/B/A.h", "cd x && git -C D:/P mv -f Content/game/a.png Content/game/b.png"], ["git mv docs/a.md docs/b.md"])

    def test_polling_loop(self) -> None:
        self.assert_shell("no-polling-wait",
                          ['until grep -q "x" f; do sleep 5; done; cat f', "until ! tasklist | grep -q git; do :; done", "while true; do sleep 1; done", "while true\ndo\n  date\n  sleep 9\ndone",
                           "until [ -f x ]; do echo waiting; sleep 5; done", "while pgrep x; do tail -1 a.log; sleep 5; done",
                           ("PowerShell", "while (Get-Process cmake) { Start-Sleep -Seconds 5 }"), ("PowerShell", "while (Get-Process cmake) { start-sleep 5 }"),
                           ("PowerShell", "While ($true) { [Threading.Thread]::Sleep(5000) }"), ("PowerShell", "Do { Start-Sleep 5 } Until (Test-Path x)")],
                          ["for name in a b; do echo $name; sleep 1; done", "git ls-files | while read f; do echo $f; done", "while read f; do :; done < list.txt", "while [ $n -lt 3 ]; do n=$((n+1)); done; sleep 1"])

    def test_sleep_then_read(self) -> None:
        self.assert_shell("no-polling-wait",
                          ["sleep 5; tail -3 a.log", "sleep 30 && cat f | grep x", "sleep 5; echo ---; tail f", "sleep 9; git log --oneline -1", "cd x; sleep 60; if [ -f y ]; then echo ok; fi",
                           "for i in 1 2 3; do tail a.log; sleep 5; done", "for i in $(seq 60); do sleep 10; done; cat a.log", "for i in 1 2; do sleep 9; test -f x && break; done",
                           ("PowerShell", "Start-Sleep -Seconds 5; Get-Content a.log"), ("PowerShell", "start-sleep 5; gc a"), ("PowerShell", "sleep 5; if (Test-Path x) { 1 }"),
                           ("PowerShell", "[Threading.Thread]::Sleep(5000); gc a"), ("PowerShell", "do { Start-Sleep 5 } until (Test-Path x)"), ("PowerShell", "do { Start-Sleep 5 } while ($busy)"),
                           ("PowerShell", "foreach ($i in 1..9) { Get-Content a -Tail 1; Start-Sleep 30 }"), ("PowerShell", "1..9 | % { gc a; sleep 30 }")],
                          ["sleep 1", "sleep 5 & cat a", "App & sleep 5; kill $!; cat log", "cat a; sleep 1", "sleep 2; py -3 retry.py", "cat > m.txt <<'EOF'\nsleep 5; cat f\nEOF", "echo 'sleep 5; cat f'",
                           ("PowerShell", "Start-Sleep 2; git push origin abc:main")])

    def test_endless_commands(self) -> None:
        self.assert_shell("no-endless-follow", ["tail -f a.log", ("Monitor", "tail -n +1 -F a.log | grep --line-buffered x"), "x | tail --follow=name a", ("PowerShell", "Get-Content a.log -Wait")],
                          ["tail -60 a.log | cut -c1-300", "tail -n 5 Full.log", "x | tail -2; rm -f b", "tail --pid=12 -f a.log", "timeout 500 tail -f a.log | grep -m1 OK"])
        self.assert_shell("no-stdin-wait", ["py -3 a.py; cat > /dev/null; ls", "cat", "cat -"],
                          ["echo x | cat > /dev/null", "cat > /dev/null <<'EOF'\nx\nEOF", "cat < a.txt", "cat a.txt"])

    def test_disk_wide_search(self) -> None:
        self.assert_shell("no-disk-wide-search",
                          ["find / -iname 'libclang*.dll'", "find /c -name a", "find C:/ -name a | head", ("PowerShell", "Get-ChildItem C:\\ -Recurse -Filter a.dll")],
                          ["find . -name a", "find /tmp -name a", "find /d/Projects -name a", "find Scripts -name '*.py'", ("PowerShell", "Get-ChildItem C:\\Temp -Recurse")])

    def test_preflight_in_a_pipe_or_shell_background(self) -> None:
        script = "bash Scripts/verify/preflight.sh --no-linux"
        self.assert_shell("no-piped-preflight",
                          [f"{script} | tail -40", f"{script} 2>&1 | tee build/p.log", f"cd D:/P && {script} |& tail", f"{script} 2>&1|grep OK", f"{script} > build/p.log 2>&1 &",
                           f"(cd D:/P && {script} > p.log 2>&1) &", f"{script} >&p.log & echo started", "py -3 -m Scripts preflight --no-linux | tail -3"],
                          [f"{script} > build/p.log 2>&1", f"{script} &> build/p.log", f"{script} || echo failed", f"{script} && echo ok", f"{script} >&2", f"{script} > a.log 2>&1; tail -3 a.log | grep OK",
                           "git show HEAD:Scripts/verify/preflight.sh | head -3", "bash Scripts/verify/preflight.sh --help | head", "py -3 -m Scripts preflight --dry-run 2>&1 | tail -5"])

    def test_build_only_in_main_tree(self) -> None:
        self.assert_shell("one-build-in-main-tree",
                          ["cd D:/P/.claude/worktrees/work-e10 && cmake --build --preset Ninja-Debug", "cmake --preset Ninja-Debug -S D:/P/.claude/worktrees/x",
                           "cd /d/Projects/Personal/LT-wt/agentcfg && cmake --build --preset Ninja-Release 2>&1 | tail -3", f"cd {WORKTREE}/build/Ninja-Debug; ctest -R foo", f"W={WORKTREE}; cd $W && ninja", f"cd {WORKTREE} && timeout -k 5 600 cmake --build --preset Ninja-Debug"],
                          ["cmake --build --preset Ninja-Debug", f"git -C {WORKTREE} log; cmake --build --preset Ninja-Debug", f"(cd {WORKTREE} && git log -1); cmake --build --preset Ninja-Debug",
                           f"cd {WORKTREE} && git log -1; cd D:/P && cmake --preset Ninja-Debug",
"cd build/Ninja-Debug && ctest -R foo",
                           f"cd {WORKTREE} && cmake -DWORK_DIR=C:/tmp/a -P Test/Run.cmake", f"cd {WORKTREE} && py -3 -m Scripts lint", f"cd {WORKTREE}; cmake --list-presets=build . | head", "echo 'cmake 는 LT-wt/x 에서 돌리지 않는다'"])

    def test_push_keeps_the_verification(self) -> None:
        self.assert_shell("no-unverified-push", ["git push --no-verify origin abc:main", "git -c core.hooksPath=/dev/null push origin abc:main", "timeout 300 git push --no-verify origin abc:main"],
                          ["git push origin abc:main", "git log --grep=push"])

    def test_shell_reading_code(self) -> None:
        self.assert_shell("no-shell-code-exploration",
                          ["grep -rn foo Source", "timeout --signal=KILL 60 grep -rn foo Source", "cd Source/Engine && cat A.h", "git grep -n foo -- Test", "sed -i 's/a/b/' Source/A.h", "ls; find Source -name '*.h'", "git ls-files | xargs grep foo Source/A.cpp",
                           f"cd {WORKTREE}/Source && git grep foo", "S=Source/Core; sed -n 1,5p $S/A.h", "c\"\"at Source/A.h", "codegraph query Foo && grep -rn Foo Source",
                           "grep -rn foo Source --include=*.h --include=*.xml", "grep -rn foo --include=* Test", "find Source ! -name '*.json'", "find Test -name 'Test*Map*' -o -name '*.xml'", "cd \"$(git rev-parse --show-toplevel)\" && cat Source/A.h",
                           "git grep -n foo -- Scripts Test",
                           ("PowerShell", "Get-Content Source/A.h | Select-String x"), ("PowerShell", "Select-String -Path Test/a.cpp -Pattern x"), ("PowerShell", "$t = Get-Content Source\\A.h; $t")],
                          ["ctest -R foo | grep Passed", "cmake --build --preset Ninja-Release 2>&1 | tail -3 | sed -n 1p", "git log --grep Source", "grep -n x build/p.log", "cat C:/Users/u/scratchpad/a.txt",
                           "grep -rn foo Scripts docs", "grep -n name Source/Game/Hub.online.json", "cat > msg.txt <<'EOF'\ngrep foo Source\nEOF", "git diff -- Source | grep '^+'",
                           "sed -n 1,80p Scripts/Test/lint/test_tool_checks.py", "find Scripts/Test -name 'test_*'", "cat build/Ninja-Debug/Source/Dev/Tools/CMakeFiles/DevTools.dir/cmake_pch.hxx",
                           "cd C:/Users/u/scratchpad/w-a; grep -rn Probe probe/Source/Engine; sed -n 1,9p dry/Source/A.h", "grep -n Tracked Source/sw.natvis Config/a.toml",
                           "grep -rn _listTarget Source --include=*.module.json", "grep -rn sw_add --include=CMakeLists.txt Source", "find Source/Game -name '*.module.json'",
                           "codegraph query \"find grep callers\" | head -20", ("PowerShell", "git ls-files Source | Select-String -Pattern 'Foo'"), ("PowerShell", "Get-Content build/p.log -Tail 20")])

    def test_shell_reading_code_is_refused_once_per_context(self) -> None:
        self.assertIn("no-shell-code-exploration", self.find_shell_refusal("cat Source/A.h", session_id="once"))
        self.assertEqual(self.find_shell_refusal("cat Source/B.h", session_id="once"), "")

    def test_refill_is_paused_while_new_workers_are_banned(self) -> None:
        import session_state
        root = tempfile.mkdtemp()
        (Path(root) / "docs").mkdir()
        for text, expected in (("- 새 작업자를 띄우지 않는다.\n", True), ("- 다른 줄\n", False)):
            (Path(root) / "docs" / "NEXT.md").write_text(text, encoding="utf-8")
            self.assertEqual(session_state.is_refill_paused(root, TABLE["_turnEnd"]), expected)

    def test_reading_a_named_file_is_never_refused(self) -> None:
        for path in ("D:/P/Source/Engine/A.h", "D:/P/Test/Unit/Core/TestA.cpp"):
            self.assertEqual(self.find_refusal("Read", {"file_path": path}), "", path)

    def test_debugger_escape(self) -> None:
        """디버거 MCP 의 명령은 셸 규칙을 비켜 간다. 대소문자 · `;` 뒤 이어 쓰기까지 본다."""
        for command in (".shell dir", "kb; .SHELL -ci \"k\" calc", "!!dir", ".create notepad.exe", ".attach 0n1234", ".load C:/x.dll", ".loadby sos clr", ".scriptload a.js", ".writemem C:/a.bin 0 L10",
                        ".dump /ma C:/a.dmp", ".logopen C:/a.log", "$<C:/a.txt", "$$>a<C:/a.txt arg", "$$><C:/a.txt", "j 1 '.shell dir'; kb"):
            for tool in ("mcp__mcp-windbg__run_cdb_command", "MCP:run_cdb_command"):
                self.assertIn("no-debugger-escape", self.find_refusal(tool, {"command": command}), command)
        for command in ("~*k", "!analyze -v", "!locks", "kb", "lm", ".reload /f", "dt sw!Foo", ".frame 3", ".ecxr"):
            self.assertEqual(self.find_refusal("mcp__mcp-windbg__run_cdb_command", {"command": command}), "", command)

    def test_generated_files_and_lint_baseline(self) -> None:
        """Edit · Write 와 셸 쓰기를 같은 경로 규칙으로 본다."""
        marked = (Path(tempfile.mkdtemp()) / "Table.json").as_posix()
        Path(marked).write_text('{"_generated": "x"}', encoding="utf-8")
        for rule, path in (("no-hand-edit-generated", "D:/P/Content/game/testbed/materials/material_graph/stone.gen.material"), ("no-hand-edit-generated", "D:/P/Content/shaders/material_graph/x_1a2b.hlsl"),
                           ("no-hand-edit-generated-json", marked), ("no-hand-edit-lint-baseline", "D:/P/Scripts/lint/tables/MagicLiteralsBaseline.json"),
                           ("no-hand-edit-lint-baseline", "D:/P/Scripts/lint/tables/NamingWordsBaseline.json"), ("no-agent-write-local-rules", "D:\\P\\.claude\\hooks\\hookrules.LOCAL.json")):
            self.assertIn(f" {rule}]", self.find_refusal("Edit", {"file_path": path}), path)
            for command in (f"echo x > '{path}'", f"sed -i s/a/b/ '{path}'", f"cp a.json '{path}'", f"echo x | tee '{path}'"):
                self.assertIn(f" {rule}]", self.find_shell_refusal(command), command)
        self.assertIn("no-agent-write-local-rules", self.find_shell_refusal("Set-Content -Path .claude/hooks/HookRules.local.json -Value '{}'", "PowerShell"))
        for path in ("D:/P/Content/game/testbed/materials/material_graph/stone.materialgraph.xml", "D:/P/Config/Dev/Hand.generated.json", "D:/P/.claude/hooks/HookRules.json"):
            self.assertEqual(self.find_refusal("Edit", {"file_path": path}), "", path)

    def test_workers_do_not_write_in_temp(self) -> None:
        worker = {"agent_id": "a1", "agent_type": "implementer"}
        call = ("Write", {"file_path": "C:/Users/u/AppData/Local/Temp/claude/s/1/scratchpad/w-a/msg.txt"})
        self.assertIn("no-agent-write-in-temp", self.find_refusal(*call, **worker))
        self.assertEqual(self.find_refusal(*call), "")

    def test_workers_stay_out_of_the_main_tree(self) -> None:
        worker = {"agent_id": "a1", "agent_type": "implementer", "cwd": MAIN_TREE}
        for tool, tool_input in (("Write", {"file_path": str(Path(MAIN_TREE) / "README.md")}), ("Bash", {"command": "echo x >> README.md"}), ("Bash", {"command": "sed -i s/a/b/ Scripts/a.py"})):
            self.assertIn("no-subagent-write-in-main-tree", self.find_refusal(tool, tool_input, **worker), tool_input)
            self.assertEqual(self.find_refusal(tool, tool_input, cwd=MAIN_TREE), "", tool_input)
            self.assertEqual(self.find_refusal(tool, tool_input, **{**worker, "agent_type": "integrator"}), "", tool_input)
        for tool, tool_input in (("Write", {"file_path": "C:/Users/u/scratchpad/a.txt"}), ("Bash", {"command": "ls > build/list.txt; ls > /dev/null 2>&1"}), ("Bash", {"command": "cd /tmp/x && echo a > b.txt"}),
                                 ("Bash", {"command": "cd $TEMP/scratchpad/w-a && py -3 scan.py > ns.txt"}), ("Bash", {"command": "cd \"$(mktemp -d)\"; echo a > b.txt"}),
                                 ("PowerShell", {"command": "$p='C:\\s\\a.py'; Set-Location (Split-Path $p); py -3 a.py > a.txt"})):
            self.assertEqual(self.find_refusal(tool, tool_input, **worker), "", tool_input)


class AdviceTest(PolicyTestCase):
    """규칙 문서 · 스킬은 호출을 막지 않고 문맥마다 한 번 알린다."""

    def test_first_read_names_the_documents_once(self) -> None:
        call = ("Read", {"file_path": "D:/P/Source/Editor/Panels/X.cpp"})
        output = self.run_call(*call)
        self.assertEqual(set(output), {"hookEventName", "additionalContext"})   # permissionDecision 을 내면 권한 확인을 건너뛴다
        for word in ("CppStyle.md", "EditorUI.md", "ponytail"):
            self.assertIn(word, output["additionalContext"])
        self.assertEqual(self.run_call(*call), {})
        self.assertIn("Rendering.md", self.find_advice("Read", {"file_path": "D:/P/Source/Engine/Rendering/Renderer/A.cpp"}))   # 처음 닿은 영역만 더 알린다
        hook_policy.on_pre_compact({"hook_event_name": "PreCompact", "session_id": "t"})
        self.assertIn("CppStyle.md", self.find_advice(*call))   # 요약된 문맥에는 문서가 없다

    def test_known_documents_and_skills_are_left_out(self) -> None:
        self.run_call("Skill", {"skill": "ponytail"})
        self.run_call("Read", {"file_path": "D:\\P\\docs\\agents\\CppStyle.md", "offset": 40, "limit": 30})
        self.assertEqual(self.run_call("Edit", {"file_path": "D:/P/Source/Core/A.h"}), {})
        self.run_call("Skill", {"skill": "superpowers:ponytail"}, agent_id="b", agent_type="implementer")   # 같은 끝 이름의 플러그인 스킬은 저장소 스킬이 아니다
        self.assertIn("ponytail", self.find_advice("Edit", {"file_path": "D:/P/Source/Core/A.h"}, agent_id="b", agent_type="implementer"))

    def test_paths_pick_their_documents(self) -> None:
        for path, names in (("D:/P/Scripts/lint/a.py", ["NamingCpp.md"]), ("D:/P/Content/shaders/a.hlsl", ["NamingCpp.md", "Rendering.md"]), ("D:/P/Test/Unit/Core/TestA.cpp", ["CppStyle.md", "Testing.md"]),
                            ("D:/P/Content/engine/automation/ui.scenario.xml", ["Testing.md", "ponytail"]), ("D:/P/Source/Engine/Platform/Input/Android/A.cpp", ["Platform.md", "source-driven-development"]),
                            ("D:/P/Source/Engine/Rendering/Graphics/RHI/Vulkan/V.cpp", ["source-driven-development"]), ("D:/P/docs/a.md", ["ponytail"]),
                            ("D:/P/Source/Engine/Network/Session/NetConnection.cpp", ["security-and-hardening"]), ("D:/P/Scripts/online/receipt_check.py", ["security-and-hardening"]),
                            ("D:/P/Source/Engine/System/Config/NetSendThrottleSettings.h", ["security-and-hardening"]), ("D:/P/Test/Unit/Engine/Network/Server/TestOpsHTTPEndpoint.cpp", ["security-and-hardening"])):
            advice = self.find_advice("Read", {"file_path": path}, agent_id=path, agent_type="implementer")
            for name in names:
                self.assertIn(name, advice, path)
        for path in ("D:/P/Source/Editor/Panels/Catalog/Model/CatalogInheritanceView.cpp", "D:/P/Test/Unit/Engine/World/Fog/TestAuthoredColorBoundary.cpp", "D:/P/Source/Game/Framework/Runtime/Base/GameplayAuthority.h"):
            self.assertNotIn("security", self.find_advice("Read", {"file_path": path}, agent_id=path, agent_type="implementer"), path)   # 낱말 머리가 아닌 login · auth
        self.assertIn("FolderLayout.md", self.find_advice("Write", {"file_path": "D:/P/Config/New.json"}))
        self.assertEqual(self.run_call("Read", {"file_path": "C:/Users/u/scratchpad/a.md"}), {})

    def test_reading_agents_get_no_editing_documents(self) -> None:
        self.assertEqual(self.run_call("Read", {"file_path": "D:/P/Source/Core/A.h"}, agent_id="s", agent_type="scout"), {})

    def test_commands_pick_their_skills(self) -> None:
        for index, (command, name) in enumerate((("git merge --no-ff w-x", "code-review-and-quality"), ("git push origin a:main", "preflight"), ("bash Scripts/verify/preflight.sh > p.log 2>&1", "preflight"),
                                                 ("py -3 -m Scripts move-asset a b", "deprecation-and-migration"), ("py -3 -m Scripts linux-verify all", "linux-verify"),
                                                 ("cd build/Bin && ./App.exe -EnableEditor -scenario=a", "scenario-debug"), ("./App.exe -gv_profileFrames=300", "performance-optimization"),
                                                 ("git worktree add -b w-x D:/LT-wt/x main", "Integration.md"))):
            self.assertIn(name, self.find_advice("Bash", {"command": command}, agent_id=f"c{index}"), command)
        for command in ("git merge-base main w-x", "git status", "git log --grep 'App.exe -scenario='"):
            self.assertEqual(self.run_call("Bash", {"command": command}, agent_id="none"), {}, command)

    def test_worker_starts_with_the_documents_of_its_prompt(self) -> None:
        """Agent 지시문의 경로로 고른 문서를 그 작업자의 SubagentStart 가 넣는다. 재개하면 같은 글을 내고, 다음 작업자에게 새지 않는다."""
        prompt = f"작업 종류: implement\n작업 폴더 {WORKTREE}. 대상 파일: Source/Editor/Panels/ · `Scripts/lint/a.py`. 완료 조건: 테스트 통과."
        self.assertEqual(self.run_call("Agent", {"subagent_type": "implementer", "model": "opus", "effort": "medium", "prompt": prompt}), {})

        def start(agent_id: str) -> str:
            return hook_policy.on_agent_start({"hook_event_name": "SubagentStart", "session_id": "t", "agent_id": agent_id, "agent_type": "implementer"})["hookSpecificOutput"]["additionalContext"]

        first = start("w1")
        for word in ("[맡은 경로의 기준]", "EditorUI.md", "CppStyle.md", "NamingCpp.md"):
            self.assertIn(word, first)
        hook_policy.on_pre_compact({"agent_id": "w1", "session_id": "t"})
        self.assertEqual(start("w1"), first)
        compact = {"hook_event_name": "SessionStart", "source": "compact", "session_id": "t", "agent_id": "w1", "agent_type": "implementer"}
        self.assertEqual(hook_policy.on_session_start(compact), {"hookSpecificOutput": {"hookEventName": "SessionStart", "additionalContext": first}})   # 요약은 시작 글을 지우고 SubagentStart 는 다시 오지 않는다
        self.assertNotIn("[맡은 경로의 기준]", start("w2"))
        self.assertEqual(self.run_call("Read", {"file_path": f"{WORKTREE}/Scripts/lint/a.py"}, agent_id="w3", agent_type="scout"), {})

    def test_only_branch_workers_get_the_branch_steps(self) -> None:
        """병합 · 검증 담당은 메인 폴더에서 빌드 · push 하므로 "push 하지 않는다" 를 받으면 안 된다."""
        for agent_type, is_worker in (("mechanical", True), ("implementer", True), ("code-simplifier:code-simplifier", True), ("integrator", False), ("scout", False)):
            context = hook_policy.on_agent_start({"hook_event_name": "SubagentStart", "session_id": "t", "agent_id": agent_type, "agent_type": agent_type})["hookSpecificOutput"]["additionalContext"]
            for word in ("merge-queue.md", "push · 병합은 하지 않는다", "docs/NEXT.md 를 고치지 않는다"):
                self.assertEqual(word in context, is_worker, (agent_type, word))

    def test_start_context_fits_the_length_cap(self) -> None:
        """10,000 자를 넘으면 앞머리만 전해진다. 모든 문서 · 스킬이 붙은 경우로 잰다."""
        everything = sorted({name for entry in TABLE["_advise"] for name in entry["names"]})
        for agent_type in TABLE["_subagentStart"]["editors"]["agentTypes"] + ["scout"]:
            hook_policy.AgentStartContext.leave("t", agent_type, everything, [])
            context = hook_policy.on_agent_start({"hook_event_name": "SubagentStart", "session_id": "t", "agent_id": agent_type, "agent_type": agent_type})["hookSpecificOutput"]["additionalContext"]
            self.assertLessEqual(len(context), 10000, agent_type)
            self.assertEqual("C++17" in context, agent_type != "scout", agent_type)


class SessionStateTest(PolicyTestCase):
    """턴 끝에 알리는 사실과 사용자 지시 장부. git 은 임시 저장소에서 돈다."""

    CLEAN_REPLY = "테스트 44 개를 돌렸고 모두 통과했습니다."

    @staticmethod
    def run_git(folder: Path, *arguments: str) -> str:
        command = ["git", "-C", str(folder), "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null", *arguments]
        return subprocess.run(command, check=True, capture_output=True, encoding="utf-8").stdout.strip()

    def make_repository(self) -> Path:
        """main 에 w-doc 을 빨리감기로, w-merged · w-old 를 병합 커밋으로 합쳤다. 갓 만든 w-fresh 는 그 뒤 main 을 빨리감기로 받았고, w-old 의 워크트리는 새 갈래 w-reused 로 다시 쓴다.
        커밋만 있는 w-open 과 통합 담당의 w-integ 워크트리도 있다."""
        root = Path(tempfile.mkdtemp()) / "main"
        root.mkdir()
        self.run_git(root, "init", "-b", "main")
        self.run_git(root, "commit", "--allow-empty", "-m", "first")
        for branch, has_commit in (("w-doc", True), ("w-merged", True), ("w-old", True), ("w-open", True), ("w-fresh", False), ("w-integ", True)):
            self.run_git(root, "worktree", "add", "-b", branch, str(root.parent / branch), "main")
            if has_commit:
                self.run_git(root.parent / branch, "commit", "--allow-empty", "-m", branch)
        self.run_git(root, "merge", "--ff-only", "w-doc")
        for branch in ("w-merged", "w-old", "w-integ"):
            self.run_git(root, "merge", "--no-ff", "-m", f"merge {branch}", branch)
        self.run_git(root.parent / "w-fresh", "merge", "--ff-only", "main")
        self.run_git(root.parent / "w-old", "switch", "-c", "w-reused")
        self.run_git(root.parent / "w-old", "merge", "--ff-only", "main")
        return root

    def stop(self, **extra: object) -> dict | None:
        return hook_policy.on_stop({"session_id": "t", "last_assistant_message": self.CLEAN_REPLY, **extra})

    @staticmethod
    def run_worker(event: str, agent_id: str, session_id: str = "t", agent_type: str = "implementer") -> None:
        hook_policy.HANDLERS[event]({"hook_event_name": event, "session_id": session_id, "agent_id": agent_id, "agent_type": agent_type})

    def use_worktree(self, agent_id: str, folder: Path, session_id: str = "t") -> None:
        """작업자가 @p folder 에서 명령을 돌린다."""
        self.run_call("Bash", {"command": f"cd {folder.as_posix()} && git status"}, session_id=session_id, agent_id=agent_id, agent_type="implementer")

    def test_merged_worktree_is_named_once_per_context(self) -> None:
        root, rules, state_dir = self.make_repository(), TABLE["_turnEnd"], hook_policy.STATE_DIR
        for branch in ("w-doc", "w-merged", "w-open"):
            self.use_worktree("w1", root.parent / branch)
        self.run_worker("SubagentStop", "w1")
        merged = session_state.list_merged_worktree_roots(str(root), rules)
        # 제 커밋이 없는 것(갓 만들어 main 을 받은 것 · 다시 쓰는 것) · 안 합친 것 · 통합 담당의 것은 빼고, 빨리감기로 합쳐진 것은 넣는다
        self.assertEqual(sorted(entry[0] for entry in merged), ["w-doc", "w-merged"])
        self.assertEqual(json.loads(json.dumps(merged)), merged)   # 문맥 상태(JSON)에 그대로 둔다
        known: set = set()
        stat = session_state.read_branch_stat(str(root), rules)
        self.assertEqual(session_state.read_branch_stat(str(root.parent / "w-open"), rules), stat)   # 워크트리에서 물어도 공통 .git 을 본다
        told = session_state.describe_leftover_worktree_roots(session_state.pick_leftover_worktree_roots(merged, state_dir, known), rules, known)
        for word in ("워크트리 2 개", "w-merged(", "main 에 합쳐짐", "끝났다고 보고한 갈래만", "git worktree remove", "git branch -d"):
            self.assertIn(word, told)
        self.assertEqual(session_state.pick_leftover_worktree_roots(merged, state_dir, known), [])
        self.assertIsNone(session_state.describe_leftover_worktree_roots([], rules, known))
        self.run_git(root.parent / "w-integ", "merge", "--no-ff", "-m", "merge w-open", "w-open")
        self.assertNotEqual(session_state.read_branch_stat(str(root), rules), stat)   # 통합 갈래가 움직이면 다시 묻는다
        merged = session_state.list_merged_worktree_roots(str(root), rules)
        fresh = session_state.describe_leftover_worktree_roots(session_state.pick_leftover_worktree_roots(merged, state_dir, known), rules, known)
        # 새로 합쳐진 것만 더 알리고, `git branch -d` 를 받는 통합 갈래를 적는다
        self.assertEqual(("w-open(" in fresh, "w-integ 에 합쳐짐" in fresh, "w-merged(" in fresh), (True, True, False))
        self.run_git(root, "checkout", "--detach")
        self.assertEqual(len(session_state.list_merged_worktree_roots(str(root), rules)), 3)   # 메인 폴더의 HEAD 가 떨어져 있어도 첫 워크트리를 빼지 않는다

    def test_worktree_of_a_running_worker_waits_until_it_stops(self) -> None:
        """작업자는 단계마다 커밋해 단계 사이에 트리가 깨끗하다. 지시문에 그 폴더가 적힌 작업자가 도는 동안에는(다른 세션의 작업자도) 지우라고 알리지 않는다."""
        root = self.make_repository()
        saved, hook_policy.PROJECT_ROOT = hook_policy.PROJECT_ROOT, str(root)
        try:
            for session_id, branch in (("t", "w-merged"), ("other", "w-doc")):
                prompt = f"작업 종류: implement\n작업 폴더: {(root.parent / branch).as_posix()} (갈래 {branch}). 범위: docs/a.md. 완료 조건: 린트 통과."
                self.assertEqual(self.run_call("Agent", {"subagent_type": "implementer", "model": "opus", "effort": "medium", "prompt": prompt}, session_id=session_id), {})
                self.run_worker("SubagentStart", branch, session_id)
                self.use_worktree(branch, root.parent / branch, session_id)
            self.assertIsNone(self.stop())
            self.run_worker("SubagentStop", "w-doc", "other")
            reason = self.stop()["reason"]
            self.assertEqual(("w-doc(" in reason, "w-merged(" in reason), (True, False))
            self.run_worker("SubagentStart", "w-merged")   # 재개해도 같은 폴더를 쓴다
            self.assertIsNone(self.stop())
            self.run_worker("SubagentStop", "w-merged")
            reason = self.stop()["reason"]
            self.assertEqual(("w-merged(" in reason, "1 → 0" in reason), (True, True))
        finally:
            hook_policy.PROJECT_ROOT = saved

    def test_worktree_is_told_only_when_its_worker_is_known_to_have_stopped(self) -> None:
        """지시문의 경로로 알 수 없는 작업자의 워크트리도 도는 동안에는 알리지 않는다. 아무도 끝났다고 하지 않은 워크트리는 끝까지 알리지 않는다."""
        root = self.make_repository()
        doc, merged = root.parent / "w-doc", root.parent / "w-merged"
        saved, hook_policy.PROJECT_ROOT = hook_policy.PROJECT_ROOT, str(root)

        def list_told(session_id: str) -> list:   # 새 세션마다 처음 묻는 것이라 이미 알린 것이 없다
            reason = (self.stop(session_id=session_id) or {}).get("reason", "")
            return [name for name in ("w-doc", "w-merged") if name + "(" in reason]

        try:
            self.assertEqual(list_told("s0"), [])   # 이 훅이 생기기 전에 띄운 작업자는 표지가 없다
            for agent_type, folder in (("implementer", doc), ("implementer", merged)):   # 쪽지는 온 차례로 받아 둘이 바뀐다
                hook_policy.AgentStartContext.leave("t", agent_type, [], [folder.as_posix() + "/"])
            self.run_worker("SubagentStart", "on-merged")
            self.run_worker("SubagentStart", "on-doc")
            self.use_worktree("on-merged", merged)
            self.run_call("Write", {"file_path": str(doc / "a.md"), "content": "x"}, agent_id="on-doc", agent_type="implementer")
            self.run_worker("SubagentStop", "on-merged")
            self.assertEqual(list_told("s1"), [])   # 바뀐 쪽지 때문에 w-merged 도 도는 것으로 보인다. 도는 w-doc 은 알리지 않는다
            self.run_worker("SubagentStop", "on-doc")
            self.assertEqual(list_told("s2"), ["w-doc", "w-merged"])
            self.use_worktree("late", merged)   # 시작 사건 없이(옛 세션) 끝난 워크트리를 다시 쓴다
            self.assertEqual(list_told("s3"), ["w-doc"])
            self.run_worker("SubagentStop", "late")
            self.assertEqual(list_told("s4"), ["w-doc", "w-merged"])
            self.use_worktree("late", merged)   # 멈춘 작업자를 깨웠는데 시작 사건이 없다
            self.assertEqual(list_told("s5"), ["w-doc"])
            prompt = f"작업 종류: implement\n{doc.as_posix()}에서 고친다. 범위: docs/a.md. 완료 조건: 린트 통과."   # 조사가 붙은 경로
            self.assertEqual(self.run_call("Agent", {"subagent_type": "implementer", "model": "opus", "effort": "medium", "prompt": prompt}), {})
            self.run_worker("SubagentStart", "next")
            self.assertEqual(list_told("s6"), [])
        finally:
            hook_policy.PROJECT_ROOT = saved

    def test_fewer_workers_are_told_without_the_limit(self) -> None:
        """표의 상한과 견주지 않는다. 사용자가 그 세션에만 올린 상한(30)은 표에 없어, 표 값 아래일 때만 알리면 그 세션에서는 알림이 나오지 않는다."""
        for running, last, expected in ((2, 3, True), (3, 3, False), (4, 3, False), (2, None, False), (29, 30, True), (4, 5, True), (0, 1, True)):
            told = session_state.describe_fewer_workers([{"type": "implementer"}] * running, last, 4)
            self.assertEqual(told is not None, expected, (running, last))
        told = session_state.describe_fewer_workers([{"type": "implementer"}, {"type": "integrator"}, {}], 4, 4)
        for word in ("4 → 3", "implementer 1 · integrator 1", "표 상한 4", "00. 진행 중인 물결", "동시에 하나"):
            self.assertIn(word, told)

    def test_editing_workers_are_counted_from_start_to_stop(self) -> None:
        tracker = session_state.WorkerTracker(hook_policy.STATE_DIR, "t")
        for agent_id, agent_type in (("w1", "implementer"), ("w2", "integrator"), ("s1", "scout")):
            self.run_worker("SubagentStart", agent_id, agent_type=agent_type)
        self.run_worker("SubagentStart", "w9", "other")
        self.assertEqual(sorted(worker["type"] for worker in tracker.list_running()), ["implementer", "integrator"])
        self.run_worker("SubagentStop", "w1")
        self.run_worker("SubagentStop", "s1", agent_type="scout")
        self.assertEqual(len(tracker.list_running()), 1)

    def test_refilled_slot_is_told_again_when_the_count_drops(self) -> None:
        """알림을 받아 다시 하는 턴 끝(stop_hook_active)에도 그 사이 채운 수는 적는다. 그 사이 더 준 것은 내려 적지 않아 다음 턴 끝이 알린다."""
        root = Path(tempfile.mkdtemp())
        self.run_git(root, "init", "-b", "main")
        saved, hook_policy.PROJECT_ROOT = hook_policy.PROJECT_ROOT, str(root)
        try:
            for agent_id in "abcd":
                self.run_worker("SubagentStart", agent_id)
            self.assertIsNone(self.stop())
            self.run_worker("SubagentStop", "a")
            self.assertIn("4 → 3", self.stop()["reason"])
            self.run_worker("SubagentStart", "e")
            self.assertIsNone(self.stop(stop_hook_active=True))
            self.run_worker("SubagentStop", "b")
            self.assertIn("4 → 3", self.stop()["reason"])
            self.run_worker("SubagentStop", "c")
            self.assertIsNone(self.stop(stop_hook_active=True))
            self.assertIn("3 → 2", self.stop()["reason"])
        finally:
            hook_policy.PROJECT_ROOT = saved

    def test_stop_reports_reply_and_turn_end_problems_together(self) -> None:
        root = self.make_repository()
        saved, hook_policy.PROJECT_ROOT = hook_policy.PROJECT_ROOT, str(root)
        try:
            self.use_worktree("w0", root.parent / "w-merged", "other")
            self.run_worker("SubagentStop", "w0", "other")
            self.run_worker("SubagentStart", "w1")
            first = self.stop(last_assistant_message="나머지 파일은 확인하지 못했습니다.")
            self.assertEqual((set(first), first["decision"]), ({"decision", "reason"}, "block"))
            for word in ("마지막 답을 다시 쓴다", "확인하지 못했", "턴을 끝내기 전에 한다", "w-merged"):
                self.assertIn(word, first["reason"])
            self.assertIsNone(self.stop())   # 알린 워크트리는 다시 알리지 않는다
            self.run_worker("SubagentStop", "w1")
            self.assertIn("1 → 0", self.stop()["reason"])
            self.assertIsNone(self.stop())
            hook_policy.on_pre_compact({"hook_event_name": "PreCompact", "session_id": "t"})
            self.assertIn("w-merged", self.stop()["reason"])   # 요약된 문맥에는 알린 사실이 없다
            self.assertIsNone(self.stop(stop_hook_active=True, last_assistant_message="확인하지 못했습니다."))
            self.assertIsNone(self.stop(session_id="w", agent_id="a1"))   # 하위 에이전트에게는 저장소 상태를 묻지 않는다
        finally:
            hook_policy.PROJECT_ROOT = saved

    def test_reply_problem_survives_a_failed_turn_end_check(self) -> None:
        saved, hook_policy.PROJECT_ROOT = hook_policy.PROJECT_ROOT, tempfile.mkdtemp()   # git 저장소가 아니라 턴 끝 점검이 진다
        try:
            with contextlib.redirect_stderr(io.StringIO()) as errors:
                output = self.stop(last_assistant_message="나머지 파일은 확인하지 못했습니다.")
            self.assertIn("확인하지 못했", output["reason"])
            self.assertIn("턴 끝 점검", errors.getvalue())
            self.assertRaises(RuntimeError, self.stop)   # 답에 문제가 없으면 점검 오류가 드러난다(진입점이 종료 코드 1 로 낸다)
        finally:
            hook_policy.PROJECT_ROOT = saved

    def test_user_requests_are_restored_after_compact(self) -> None:
        submit = hook_policy.HANDLERS["UserPromptSubmit"]
        opened = "<ide_opened_file>The user opened the file d:/P/a.md in the IDE.</ide_opened_file>\n"
        for prompt in ("워크트리 지워", "<task-notification>끝</task-notification>", "<command-name>/clear</command-name>\n<command-message>clear</command-message>\n<command-args></command-args>", "",
                       "다음 물결은 에디터부터 해. " + "가" * 3000, opened + "<WaitUntil> gave up 이 또 나와", "줄\u2028나눔\u2029글자\u0085셋", "문서는 바로 push 해"):
            submit({"session_id": "t", "prompt": prompt})
        self.assertIsNone(hook_policy.on_session_start({"session_id": "t", "source": "startup"}))
        worker = {"hook_event_name": "SessionStart", "session_id": "t", "source": "compact", "agent_id": "a1", "agent_type": "scout"}
        self.assertNotIn("워크트리 지워", hook_policy.on_session_start(worker)["hookSpecificOutput"]["additionalContext"])   # 사용자와 나눈 말은 메인 세션의 것이다
        self.assertIsNone(hook_policy.on_session_start({"session_id": "none", "source": "compact"}))
        with next(Path(hook_policy.STATE_DIR).glob("prompts-t*")).open("a", encoding="utf-8") as stream:
            stream.write('["12-25 10:00", "쓰다가 끊긴 줄')
        output = hook_policy.on_session_start({"session_id": "t", "source": "compact"})["hookSpecificOutput"]
        self.assertEqual(set(output), {"hookEventName", "additionalContext"})
        context = output["additionalContext"]
        self.assertLessEqual(len(context), 10000)
        for word in ("한 말 5 개", " <WaitUntil> gave up 이 또 나와", "줄\u2028나눔\u2029글자\u0085셋"):   # `<` 로 시작해도 사람 말이고, 줄 나눔 글자가 든 글도 한 줄이다
            self.assertIn(word, context)
        self.assertLess(context.index("워크트리 지워"), context.index("문서는 바로 push 해"))
        for word in ("task-notification", "command-name", "ide_opened_file", "끊긴 줄", "가" * (TABLE["_turnEnd"]["promptLetters"] + 1)):
            self.assertNotIn(word, context)
        count, text = session_state.PromptHistory(hook_policy.STATE_DIR, "t").format_recent(30)
        self.assertEqual((count, text.endswith("문서는 바로 push 해"), "워크트리" in text), (5, True, False))   # 넘치면 최근 것만 남긴다

    def submit(self, prompt: str, **extra: object) -> dict | None:
        return hook_policy.HANDLERS["UserPromptSubmit"]({"hook_event_name": "UserPromptSubmit", "session_id": "t", "prompt": prompt, **extra})

    @staticmethod
    def mark(*pairs: str) -> tuple[int, str]:
        with contextlib.redirect_stderr(io.StringIO()) as errors:
            return session_state.main(["t", *pairs]), errors.getvalue()

    def use_next_repository(self) -> Path:
        """docs/NEXT.md 가 한 시간 전에 커밋된 저장소와 워크트리 `other` 를 만들고 훅이 그 저장소를 보게 한다."""
        root = Path(tempfile.mkdtemp()) / "main"
        (root / "docs").mkdir(parents=True)
        self.run_git(root, "init", "-b", "main")
        (root / "docs" / "NEXT.md").write_text("- 첫 줄\n- 둘째 줄\n", encoding="utf-8")
        self.run_git(root, "add", ".")
        self.run_git(root, "commit", "-m", "first", "--date", f"@{int(time.time()) - 3600} +0000")
        self.run_git(root, "worktree", "add", "-b", "other", str(root.parent / "other"), "main")
        for folder in (root, root.parent / "other"):
            os.utime(folder / "docs" / "NEXT.md", (time.time() - 3600,) * 2)
        self.addCleanup(setattr, hook_policy, "PROJECT_ROOT", hook_policy.PROJECT_ROOT)
        hook_policy.PROJECT_ROOT = str(root)
        return root

    def test_unmarked_request_is_returned_once(self) -> None:
        self.use_next_repository()
        context = self.submit("그림자를 고쳐")["hookSpecificOutput"]["additionalContext"]
        self.assertIn("session_state.py t 1=next`", context)
        self.submit("상태는?")   # 턴 도중에 덧보낸 말도 같은 사건으로 온다
        output = self.stop()
        self.assertEqual(output["decision"], "block")
        for word in ("말 2 개", "1. 그림자를 고쳐", "2. 상태는?", "session_state.py t 1=next 2=next`"):
            self.assertIn(word, output["reason"])
        self.submit("하나 더")
        self.assertIn("말 1 개", self.stop(stop_hook_active=True)["reason"])   # 다시 하는 사이에 온 말도 한 번은 돌려보낸다
        self.assertIsNone(self.stop(stop_hook_active=True))
        self.assertIsNone(self.stop())

    def test_marked_requests_end_the_turn(self) -> None:
        self.use_next_repository()
        for prompt in ("이름을 바꿔", "상태는?"):
            self.submit(prompt)
        self.assertEqual(self.mark("1=done", "2=none"), (0, ""))
        self.assertIsNone(self.stop())
        for pairs in ((), ("1=later",), ("x=done",)):
            self.assertEqual(self.mark(*pairs)[0], 2, pairs)
        code, errors = self.mark("9=done")
        self.assertEqual((code, "9 번 말은 장부에 없다" in errors), (1, True))

    def test_next_needs_a_written_line(self) -> None:
        root = self.use_next_repository()
        other = root.parent / "other"
        self.submit("나중에 그림자를 고쳐")
        code, errors = self.mark("1=next")
        self.assertEqual((code, "NEXT.md" in errors), (1, True))
        (other / "docs" / "NEXT.md").write_text("- 첫 줄\n", encoding="utf-8")
        self.assertEqual(self.mark("1=next")[0], 1)   # 끝난 줄을 지우기만 했다
        self.assertIn("1. 나중에 그림자를 고쳐", self.stop()["reason"])
        (other / "docs" / "NEXT.md").write_text("- 첫 줄\n- 그림자를 고친다\n", encoding="utf-8")
        self.assertEqual(self.mark("1=next"), (0, ""))   # 다른 워크트리의 커밋 전 내용
        self.run_git(other, "commit", "-am", "old", "--date", f"@{int(time.time()) - 1800} +0000")
        self.submit("안개도")
        self.assertEqual(self.mark("2=next")[0], 1)   # 옮겨 온 옛 커밋은 커밋 시각만 새것이다
        self.run_git(other, "switch", "--detach")
        (other / "docs" / "NEXT.md").write_text("- 첫 줄\n- 그림자를 고친다\n- 안개\n", encoding="utf-8")
        self.run_git(other, "commit", "-am", "new")
        self.assertEqual(self.mark("2=next"), (0, ""))   # 갈래 없는 워크트리의 커밋
        self.assertIsNone(self.stop())

    def test_only_words_of_the_user_are_requests(self) -> None:
        self.use_next_repository()
        for prompt in ("<task-notification>끝</task-notification>", '<agent-message from="a1">\n[Subagent hand-back] 다음에 고칠 것\n</agent-message>', "<system-reminder>x</system-reminder>"):
            self.assertIsNone(self.submit(prompt), prompt)
        self.assertIsNone(self.submit("작업자에게 온 말", agent_id="a1"))
        with (Path(hook_policy.STATE_DIR) / "prompts-t.jsonl").open("a", encoding="utf-8") as stream:
            stream.write('["12-25 10:00", "표시가 생기기 전의 말"]\n')
        self.assertIsNone(self.stop())
        self.submit("고쳐")
        self.assertIsNone(self.stop(agent_id="a1"))
        self.assertIn("2. 고쳐", self.stop()["reason"])


class LocalOverrideTest(PolicyTestCase):
    """git 밖 덮어쓰기 파일은 알림 하나만 끈다. 꼴이 틀리면 모든 도구 호출을 거절로 닫는다."""

    def test_named_advice_is_the_only_one_skipped(self) -> None:
        Path(hook_policy.LOCAL_RULES_PATH).write_bytes('\ufeff{"disableRule": "cpp"}'.encode())   # PowerShell 이 붙이는 BOM 도 읽는다
        table = hook_policy.RuleTable.build_cache()["table"]
        self.assertEqual([entry["name"] for entry in TABLE["_advise"] if entry["name"] != "cpp"], [entry["name"] for entry in table["_advise"]])
        self.assertEqual(len(table["_refuse"]), len(TABLE["_refuse"]))
        context = self.run_main({"hook_event_name": "SubagentStart", "agent_id": "a", "agent_type": "scout"})[1]["hookSpecificOutput"]["additionalContext"]
        self.assertIn("알림 cpp 을 껐다", context)

    def test_broken_override_refuses_every_tool_call(self) -> None:
        call = {"hook_event_name": "PreToolUse", "tool_name": "Read", "tool_input": {"file_path": "D:/P/README.md"}}
        for data, words in {b"{ broken": "읽지 못한다", b"": "읽지 못한다", b'{"disableRules": ["cpp"]}': "꼴은", b'{"disableRule": ["a", "b"]}': "꼴은", b'{"disableRule": "no-such-rule"}': "HookRules.json 에 없다",
                            b'{"disableRule": "no-git-stash"}': "끌 수 없다", b"\xff\xfe{}": "읽지 못한다"}.items():
            Path(hook_policy.LOCAL_RULES_PATH).write_bytes(data)
            code, output = self.run_main(call)
            self.assertEqual((code, output["hookSpecificOutput"]["permissionDecision"]), (0, "deny"), data)
            for expected in (words, hook_policy.LOCAL_RULES_PATH):   # 어느 파일이 왜 깨졌는지 거절 글에 있다
                self.assertIn(expected, output["hookSpecificOutput"]["permissionDecisionReason"], data)
        os.remove(hook_policy.LOCAL_RULES_PATH)
        self.assertEqual(self.run_main(call), (0, None))   # 지우면 바로 풀린다

    def test_state_folder_of_another_user_refuses_every_tool_call(self) -> None:
        """POSIX 의 임시 폴더는 여러 사용자가 함께 쓴다. 다른 사용자가 먼저 만들어 둔 상태 폴더에서는 사용자 지시 장부 · 규칙 캐시를 읽지도 쓰지도 않는다.
        Windows 에는 `os.getuid` 가 없어 넣어 본다."""
        call = {"hook_event_name": "PreToolUse", "tool_name": "Read", "tool_input": {"file_path": "D:/P/README.md"}}
        owner, saved = os.stat(hook_policy.STATE_DIR).st_uid, getattr(os, "getuid", None)
        try:
            os.getuid = lambda: owner + 1
            self.assertTrue(hook_policy.find_state_dir().endswith(f"claude-hook-policy-{owner + 1}"))   # 사용자마다 한 폴더
            code, output = self.run_main(call)
            self.assertEqual((code, output["hookSpecificOutput"]["permissionDecision"]), (0, "deny"))
            self.assertIn(hook_policy.STATE_DIR, output["hookSpecificOutput"]["permissionDecisionReason"])
            code, _ = self.run_main({"hook_event_name": "UserPromptSubmit", "prompt": "남은 일은?"})
            self.assertEqual((code, list(Path(hook_policy.STATE_DIR).glob("prompts-*"))), (1, []))
            os.getuid = lambda: owner
            self.assertEqual(self.run_main(call), (0, None))
        finally:
            if saved is None:
                del os.getuid
            else:
                os.getuid = saved


class AgentPromptTest(unittest.TestCase):
    """작업 종류 표에 맞는 종류 · 모델 · effort 만 받는다."""

    EDIT_TEXT = " 대상 파일 A.cpp. 완료 조건: 테스트 통과."

    @staticmethod
    def find_refusal(kind: str, subagent_type: str, grade: str, text: str = "", rules: dict | None = None) -> str:
        model, effort = grade.split()
        call = {"subagent_type": subagent_type, "model": model, "effort": effort, "prompt": f"작업 종류: {kind}\n{text}"}
        return find_agent_prompt_refusal(call, rules or TABLE["_agentPrompt"], TABLE["_subagentStart"]["editors"]["agentTypes"]) or ""

    def test_default_grade_of_every_kind(self) -> None:
        """기본값 표(사용자 결정 2026-12-25)."""
        defaults = {"find": "haiku low", "web": "haiku low", "survey": "sonnet medium", "script-run": "haiku low", "mechanical": "sonnet low", "fix": "sonnet medium", "implement": "sonnet high",
                    "simplify": "sonnet high", "restructure": "opus high", "review": "opus high", "plan": "opus high"}
        self.assertEqual({name: kind["grades"][0] for name, kind in TABLE["_agentPrompt"]["kinds"].items()}, defaults)

    def test_kind_and_grade_must_match_the_table(self) -> None:
        self.assertEqual(self.find_refusal("find", "scout", "haiku low"), "")
        self.assertIn("haiku low | haiku medium", self.find_refusal("find", "scout", "opus low"))
        self.assertIn("subagent_type", self.find_refusal("restructure", "code-simplifier:code-simplifier", "opus high", self.EDIT_TEXT))
        self.assertIn("작업 종류", self.find_refusal("whatever", "scout", "haiku low"))
        self.assertIn("작업 종류", find_agent_prompt_refusal({"subagent_type": "scout", "prompt": "찾는다"}, TABLE["_agentPrompt"], []))
        self.assertIn("model", self.find_refusal("implement", "implementer", "sonnet medium", self.EDIT_TEXT))

    def test_editing_kind_needs_scope_and_done_condition(self) -> None:
        self.assertIn("완료 조건", self.find_refusal("implement", "implementer", "opus medium", "고친다"))
        self.assertEqual(self.find_refusal("implement", "implementer", "opus medium", self.EDIT_TEXT), "")

    def test_editing_kinds_run_only_in_agents_with_the_worker_rules(self) -> None:
        """작업 규칙은 주입 글에만 있다. 그 글을 받지 않는 에이전트로 고치는 일을 띄우면 규칙 없이 돈다."""
        kinds, editors = TABLE["_agentPrompt"]["kinds"], TABLE["_subagentStart"]["editors"]["agentTypes"]
        for name, kind in kinds.items():
            if kind["edits"]:
                self.assertLessEqual(set(kind["subagentTypes"]), set(editors), name)
        loose = {**TABLE["_agentPrompt"], "kinds": {"implement": {**kinds["implement"], "subagentTypes": ["general-purpose"]}}}
        self.assertIn("주입받는 에이전트", self.find_refusal("implement", "general-purpose", "opus medium", self.EDIT_TEXT, loose))

    def test_lower_and_higher_grade_need_evidence(self) -> None:
        for kind, agent, grade, words, evidence in (("mechanical", "mechanical", "haiku low", "옛 이름", " 옛 이름 → 새 이름 표: A → B."), ("fix", "implementer", "haiku medium", "옛 글", " 옛 글: a 를 새 글: b 로."),
                                                    ("survey", "surveyor", "haiku medium", "세는 명령", " 세는 명령: rg -c X. 남은 수 / 전체 수."), ("restructure", "integrator", "opus xhigh", "충돌", " 갈래 사이 충돌을 푼다.")):
            self.assertIn(words, self.find_refusal(kind, agent, grade, self.EDIT_TEXT), kind)
            self.assertEqual(self.find_refusal(kind, agent, grade, self.EDIT_TEXT + evidence), "", kind)
            self.assertEqual(self.find_refusal(kind, agent, TABLE["_agentPrompt"]["kinds"][kind]["grades"][0], self.EDIT_TEXT), "", kind)

    def test_script_run_needs_its_own_text(self) -> None:
        self.assertIn("돌릴 명령", self.find_refusal("script-run", "mechanical", "haiku low", self.EDIT_TEXT))
        self.assertEqual(self.find_refusal("script-run", "mechanical", "haiku low", self.EDIT_TEXT + " 돌릴 명령 목록과 차례는 아래와 같다. 기대와 다르면 멈추고 보고한다. 손 편집 금지."), "")

    def test_fixed_output_constraint_is_refused(self) -> None:
        frozen = self.EDIT_TEXT + " 출력 형식 · 보고 JSON 칸은 바꾸지 않는다."
        self.assertIn("넣으면 안 되는 것", self.find_refusal("implement", "implementer", "opus medium", frozen))
        self.assertEqual(self.find_refusal("implement", "implementer", "opus medium", frozen + " 차이가 결함이면 옳은 쪽으로 맞춰 합친다."), "")
        self.assertEqual(self.find_refusal("implement", "implementer", "opus medium", self.EDIT_TEXT + " 동작은 바꾸지 않는다."), "")

    def test_inherited_call_and_refused_isolation(self) -> None:
        self.assertIsNone(find_agent_prompt_refusal({"subagent_type": "fork", "prompt": "이어서"}, TABLE["_agentPrompt"], []))
        self.assertIsNotNone(find_agent_prompt_refusal({"subagent_type": "fork", "isolation": "worktree", "prompt": "x"}, TABLE["_agentPrompt"], []))


class ReplyTest(unittest.TestCase):
    def test_last_reply_refuses_unchecked_endings(self) -> None:
        for text in ("같은 결함이 다른 곳에도 있을 수 있습니다. 나머지 파일은 확인하지 못했습니다.", "정적 검사는 확인하지 못했다.", "나머지 두 곳은 같은 방식으로 규칙을 더하면 막을 수 있습니다.",
                     "규칙 29 로 합치는 쪽을 원하시면 그렇게 하겠습니다.", "This is an English reply that goes on for a good while to pass the minimum letters rule.", "본 트리에서 돌렸다."):
            self.assertTrue(find_reply_problems(text, TABLE["_reply"]), text)
        for text in ("Scripts 259 개를 전수 검사했고 정의 없는 이름은 0 개입니다.", "확인 불가 사유: 실기기가 필요하다. 다른 곳에도 있을 수 있다.", "사용자 결정 필요: 옛 Derived 백업 폴더를 지울까요, 옮길까요?"):
            self.assertEqual(find_reply_problems(text, TABLE["_reply"]), [], text)


class HookEntryTest(unittest.TestCase):
    """진입점이 사건마다 훅 계약의 꼴로 낸다(code.claude.com/docs/en/hooks): 종료 코드 0 과 JSON 객체 하나, 낼 것이 없으면 빈 출력."""

    environment = {**os.environ, "TMPDIR": tempfile.mkdtemp()}   # 상태 · 규칙 캐시를 이 테스트만의 폴더에 둔다

    def run_entry(self, payload: dict | bytes) -> subprocess.CompletedProcess:
        data = payload if isinstance(payload, bytes) else json.dumps({"session_id": "entry", **payload}).encode()
        return subprocess.run([sys.executable, "-I", "-S", str(HOOK_FOLDER / "hook_entry.py")], input=data, capture_output=True, env=self.environment)

    def read_output(self, payload: dict) -> dict | None:
        result = self.run_entry(payload)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        return json.loads(result.stdout.decode("utf-8")) if result.stdout else None

    def test_tool_events(self) -> None:
        output = self.read_output({"hook_event_name": "PreToolUse", "tool_name": "Bash", "tool_input": {"command": "git stash"}})["hookSpecificOutput"]
        self.assertEqual((set(output), output["hookEventName"], output["permissionDecision"]), ({"hookEventName", "permissionDecision", "permissionDecisionReason"}, "PreToolUse", "deny"))
        self.assertIsNone(self.read_output({"hook_event_name": "PreToolUse", "tool_name": "Bash", "tool_input": {"command": "git status"}}))
        call = {"hook_event_name": "PreToolUse", "tool_name": "Agent", "tool_input": {"subagent_type": "scout", "model": "opus", "effort": "low", "prompt": "작업 종류: find\nX 를 찾는다"}}
        self.assertIn("opus low", self.read_output(call)["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(self.read_output({**call, "tool_input": {**call["tool_input"], "model": "haiku"}}))
        cursor = self.read_output({"hook_event_name": "preToolUse", "conversation_id": "c", "tool_name": "Shell", "tool_input": {"command": "git stash"}})
        self.assertEqual(cursor["hookSpecificOutput"]["permissionDecision"], "deny")

    def test_other_events(self) -> None:
        output = self.read_output({"hook_event_name": "SubagentStart", "agent_id": "a1", "agent_type": "integrator"})["hookSpecificOutput"]
        self.assertEqual((set(output), output["hookEventName"]), ({"hookEventName", "additionalContext"}, "SubagentStart"))
        self.assertIsNone(self.read_output({"hook_event_name": "PreCompact", "trigger": "auto"}))   # 표준 출력은 요약 지시가 된다
        english = "This is an English reply that goes on for a good while to pass the minimum letters rule."
        output = self.read_output({"hook_event_name": "Stop", "stop_hook_active": False, "last_assistant_message": english})
        self.assertEqual((set(output), output["decision"]), ({"decision", "reason"}, "block"))
        self.assertIsNone(self.read_output({"hook_event_name": "Stop", "stop_hook_active": True, "last_assistant_message": english}))
        clean = self.read_output({"hook_event_name": "Stop", "last_assistant_message": "테스트 44 개를 돌렸고 모두 통과했습니다."})
        self.assertNotIn("마지막 답", (clean or {}).get("reason", ""))   # 이 저장소에 합쳐진 워크트리가 남아 있으면 그 사실은 알린다
        output = self.read_output({"hook_event_name": "UserPromptSubmit", "prompt": "남은 일은?"})["hookSpecificOutput"]
        self.assertEqual((set(output), output["hookEventName"]), ({"hookEventName", "additionalContext"}, "UserPromptSubmit"))
        command = [sys.executable, str(HOOK_FOLDER / "session_state.py"), "entry", "1=none"]   # 알린 명령은 훅과 다른 프로세스에서 같은 장부를 찾는다
        self.assertEqual(subprocess.run(command, capture_output=True, env=self.environment).returncode, 0)
        self.assertIsNone(self.read_output({"hook_event_name": "SubagentStop", "agent_id": "a1", "agent_type": "integrator"}))
        output = self.read_output({"hook_event_name": "SessionStart", "source": "compact"})["hookSpecificOutput"]
        self.assertEqual((set(output), output["hookEventName"], "남은 일은?" in output["additionalContext"]), ({"hookEventName", "additionalContext"}, "SessionStart", True))

    def test_stop_reads_the_session_log_when_the_reply_is_not_in_the_input(self) -> None:
        transcript = Path(self.environment["TMPDIR"]) / "transcript.jsonl"
        reply = "나머지 파일은 확인하지 못했습니다.\u2028둘째 줄\u0085셋째 줄"   # 기록에 그대로 적히는 줄 나눔 글자에서 줄을 자르면 이 답을 읽지 못한다
        lines = [{"type": "assistant", "message": {"content": [{"type": "text", "text": reply}]}}, {"type": "assistant", "message": {"content": [{"type": "tool_use", "name": "Read"}]}}]
        transcript.write_text("\n".join(json.dumps(line, ensure_ascii=False) for line in lines) + "\n깨진 줄\n", encoding="utf-8")
        self.assertIn("확인하지 못했", self.read_output({"hook_event_name": "Stop", "transcript_path": str(transcript)})["reason"])

    def test_unknown_event_or_broken_input_is_a_visible_error(self) -> None:
        for payload in ({"hook_event_name": "SessionEnd"}, {}, b"", b"[1, 2]", b"{ broken"):
            result = self.run_entry(payload)
            self.assertEqual((result.returncode, result.stdout), (1, b""), payload)
            self.assertTrue(result.stderr, payload)

    def test_hook_call_latency_is_reported(self) -> None:
        """통과하는 Bash 호출의 시간을 찍는다. 기계 · 부하마다 달라 판정은 바꾸지 않는다. 작업자가 많이 돌면 p95 는 부하를 재므로 최솟값을 함께 본다.
        최솟값이 예산을 넘으면 `-X importtime` 으로 re · json 이 도구 사건에 들어왔는지 본다."""
        payload = {"hook_event_name": "PreToolUse", "tool_name": "Bash", "tool_input": {"command": "git status"}}
        budget, durations = read_verify_number("_hookBudgetMilliseconds"), []
        for _ in range(20):
            started = time.perf_counter()
            self.read_output(payload)
            durations.append((time.perf_counter() - started) * 1000.0)
        durations.sort()
        print(f"\n[tool-policy] 훅 호출 최솟값 {durations[0]:.0f} · 중앙값 {durations[10]:.0f} · p95 {durations[18]:.0f} ms (예산 {budget} ms){' - 경고: 최솟값이 예산을 넘었다' if durations[0] > budget else ''}")


class RuleTableTest(PolicyTestCase):
    def test_table_head(self) -> None:
        require_table(HOOK_FOLDER / "HookRules.json")

    def test_every_rule_field_is_read(self) -> None:
        """코드가 모르는 칸은 조용히 무시돼 그 조건이 꺼진 채 돈다."""
        common = {"_comment", "name", "kind", "hint", "isOncePerContext"}
        fields = {"shell": {"shell", "directory"}, "shellRead": {"path", "exceptPath"}, "write": {"path", "exceptPath", "jsonKey", "isMainTreeOnly", "isAgentOnly", "exceptAgentTypes"},
                  "debugger": {"debugger"}}
        for rule in TABLE["_refuse"]:
            self.assertLessEqual(set(rule), common | fields[rule["kind"]], rule["name"])
        for entry in TABLE["_advise"]:
            self.assertLessEqual(set(entry), {"_comment", "name", "path", "exceptPath", "isNewFileOnly", "shell", "names"}, entry["name"])
        for section in ("_refuse", "_advise"):
            names = [rule["name"] for rule in TABLE[section]]
            self.assertEqual(len(names), len(set(names)), section)
        self.assertEqual(set(TABLE["_turnEnd"]), {"_comment", "integrationBranches", "keepBranch", "shownWorktrees", "promptLetters", "promptContextLetters", "promptReminderLetters", "harnessTags", "refillPausedPattern"})

    def test_skills_loaded_at_start_match_the_agent_definitions(self) -> None:
        """표가 "이미 실려 있다" 고 본 스킬은 에이전트 정의의 `skills` 칸이 실제로 싣는 것이어야 한다. 실린 스킬은 처음 닿은 경로에서 다시 알리지 않는다.
        칸은 공식 문서(code.claude.com/docs/en/sub-agents)가 보이는 YAML 목록 꼴로만 적는다. 한 줄 꼴(`skills: a, b`)은 문서에 `tools` 에만 있다."""
        editors = TABLE["_subagentStart"]["editors"]
        self.assertLessEqual(set(editors["preloadedSkills"]), set(editors["agentTypes"]))
        for agent in [name for name in editors["agentTypes"] if ":" not in name]:
            head = (HOOK_FOLDER.parent / "agents" / f"{agent}.md").read_text(encoding="utf-8").split("\n---\n")[0]
            self.assertNotRegex(head, r"(?m)^skills: *\S", agent)
            found = re.search(r"(?m)^skills:\n((?:  - .+\n?)+)", head)
            self.assertEqual(re.findall(r"(?m)^  - (.+)$", found.group(1)) if found else [], editors["preloadedSkills"].get(agent, []), agent)
        with tempfile.TemporaryDirectory() as folder:
            saved, hook_policy.STATE_DIR = hook_policy.STATE_DIR, folder
            try:
                for agent_type, is_told in (("implementer", False), ("code-simplifier:code-simplifier", True)):
                    hook_policy.on_agent_start({"hook_event_name": "SubagentStart", "session_id": "p", "agent_id": agent_type, "agent_type": agent_type})
                    call = {"hook_event_name": "PreToolUse", "session_id": "p", "agent_id": agent_type, "agent_type": agent_type, "tool_name": "Read", "tool_input": {"file_path": "D:/P/Source/Core/A.h"}}
                    advice = hook_policy.on_pre_tool_use(call)["hookSpecificOutput"]["additionalContext"]
                    self.assertEqual(("CppStyle.md" in advice, "ponytail" in advice), (True, is_told), agent_type)
            finally:
                hook_policy.STATE_DIR = saved

    def test_advice_points_at_existing_documents_and_skills(self) -> None:
        root = get_project_root()
        index = (root / "AGENTS.md").read_text(encoding="utf-8")
        for name in {name for entry in TABLE["_advise"] for name in entry["names"]}:
            kind, _, stem = name.partition(":")
            if kind == "skill":
                self.assertTrue((root / ".claude" / "skills" / stem / "SKILL.md").is_file(), name)
            else:
                self.assertTrue((root / "docs" / "agents" / f"{stem}.md").is_file(), name)
                self.assertIn(f"(docs/agents/{stem}.md)", index, name)

    def test_agents_of_the_kinds_are_defined_with_the_default_model(self) -> None:
        """에이전트 정의의 model 은 그 에이전트를 쓰는 종류의 기본 모델이다. `플러그인:에이전트` 와 내장 에이전트는 정의가 저장소 밖에 있다."""
        models = {}
        for kind in TABLE["_agentPrompt"]["kinds"].values():
            for agent in kind["subagentTypes"]:
                models.setdefault(agent, set()).add(kind["grades"][0].split()[0])
        for agent in [name for name in models if ":" not in name and name not in ("web-fetch", "Plan")]:
            text = (HOOK_FOLDER.parent / "agents" / f"{agent}.md").read_text(encoding="utf-8")
            self.assertIn(re.search(r"(?m)^model: (\w+)$", text).group(1), models[agent], agent)

    def test_json_without_the_json_package_matches_json(self) -> None:
        value = {"a": [1, 2.5, None, True, False, "줄\n\"따옴표\"\t\\"], "b": {"c": 1.7e9, "d": ""}, "e": -3}
        self.assertEqual(json.loads(hook_policy.dump_json(value)), value)
        self.assertEqual(hook_policy.parse_json(" \n" + json.dumps(value, ensure_ascii=False)), value)
        self.assertRaises(ValueError, hook_policy.parse_json, "")

    def test_rule_cache_is_rebuilt_when_a_table_changes(self) -> None:
        hook_policy.RuleTable()
        cache_path = hook_policy.RuleTable.cache_path()
        self.assertIsNotNone(hook_policy.RuleTable.read_cache(cache_path))
        status = os.stat(hook_policy.RULES_PATH)
        os.utime(hook_policy.RULES_PATH, ns=(status.st_atime_ns, status.st_mtime_ns + 1000))
        try:
            self.assertIsNone(hook_policy.RuleTable.read_cache(cache_path))
        finally:
            os.utime(hook_policy.RULES_PATH, ns=(status.st_atime_ns, status.st_mtime_ns))


class HookRegistrationTest(unittest.TestCase):
    """settings.json 의 등록이 진입점 · 규칙과 어긋나면 그 사건 · 도구의 규칙이 알림 없이 꺼진다."""

    hooks = json.loads((HOOK_FOLDER.parent / "settings.json").read_text(encoding="utf-8"))["hooks"]

    @staticmethod
    def is_matched(matcher: str, tool: str) -> bool:
        """훅 문서 "Matcher patterns": 글자 · 숫자 · `_` · `-` · 공백 · `,` · `|` 뿐이면 정확한 이름 목록, 그 밖은 앵커 없는 정규식이다."""
        if re.fullmatch(r"[A-Za-z0-9_\- ,|]*", matcher):
            return tool in [name.strip() for name in re.split(r"[|,]", matcher)]
        return re.search(matcher, tool) is not None

    def test_every_registered_event_runs_the_one_entry(self) -> None:
        """셸 없는 exec 꼴 하나다(까닭과 수치는 hook_entry.py). 훅이 뜨지 못하면 도구 호출만 막는다: 다른 사건을 막으면 글을 보내거나 요약할 수 없다."""
        entry_hook = {"type": "command", "command": "python", "args": ["-I", "-S", "${CLAUDE_PROJECT_DIR}/.claude/hooks/hook_entry.py"]}
        self.assertEqual(set(self.hooks), set(hook_policy.HANDLERS))
        for event, entries in self.hooks.items():
            for entry in entries:
                self.assertEqual(entry["hooks"], [{**entry_hook, "onFailure": "block"} if event == "PreToolUse" else entry_hook], event)
        self.assertEqual(self.hooks["SessionStart"][0]["matcher"], "compact")

    def test_registered_command_runs_as_written(self) -> None:
        """등록한 낱말 그대로 셸 없이 띄운다. PATH 의 python 이 파이썬 3 이 아닌 기계는 여기서 진다."""
        hook = self.hooks["PreToolUse"][0]["hooks"][0]
        arguments = [argument.replace("${CLAUDE_PROJECT_DIR}", str(HOOK_FOLDER.parents[1])) for argument in hook["args"]]
        payload = {"hook_event_name": "PreToolUse", "session_id": "registered", "tool_name": "Bash", "tool_input": {"command": "git stash"}}
        result = subprocess.run([hook["command"], *arguments], input=json.dumps(payload).encode(), capture_output=True, env=HookEntryTest.environment)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        self.assertIn("no-git-stash", json.loads(result.stdout.decode("utf-8"))["hookSpecificOutput"]["permissionDecisionReason"])

    def test_registered_tools_cover_every_tool_the_policy_reads(self) -> None:
        matcher = self.hooks["PreToolUse"][0]["matcher"]
        for tool in hook_policy.SHELL_TOOLS + hook_policy.WRITE_TOOLS + ("Read", "Grep", "Skill", "Agent", "Shell", "mcp__mcp-windbg__run_cdb_command", "mcp__codegraph__codegraph_explore", "MCP:run_cdb_command"):
            self.assertTrue(self.is_matched(matcher, tool), tool)


if __name__ == "__main__":
    unittest.main()
