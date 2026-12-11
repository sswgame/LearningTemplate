"""ToolPolicy 판정 테스트: py -3 .claude/hooks/test_tool_policy.py"""
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tool_policy  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "Scripts"))
from common.config_file import require_table  # noqa: E402  표 머리 확인은 Scripts 의 한 곳
from common.verify_config import read_verify_number  # noqa: E402  Verify.json 읽기는 Scripts 의 한 곳


class ToolPolicyTest(unittest.TestCase):
    def setUp(self):
        tool_policy.STATE_DIR = tempfile.mkdtemp()

    @staticmethod
    def pre(tool, tool_input):
        return tool_policy.ToolPolicy({"hook_event_name": "PreToolUse", "session_id": "t", "tool_name": tool, "tool_input": tool_input}).on_pre_tool_use()

    @staticmethod
    def post(tool, tool_input):
        tool_policy.ToolPolicy({"hook_event_name": "PostToolUse", "session_id": "t", "tool_name": tool, "tool_input": tool_input}).on_post_tool_use()

    def read_docs(self, *names):
        """규칙 문서를 읽은 표지(doc:<이름>). 절만 읽어도(offset · limit) 남는다."""
        for name in names:
            self.post("Read", {"file_path": f"D:/P/docs/agents/{name}.md", "offset": 40, "limit": 30})

    def test_reading_source_needs_symbol_tool_per_file(self):
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:\\P\\Source\\Engine\\A.h"}))
        self.assertIsNotNone(self.pre("Bash", {"command": "sed -n 1,5p Source/Engine/A.h"}))
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/A.h"}))
        self.assertIn("codegraph-before-reading-source-file", self.pre("Read", {"file_path": "D:/P/Source/Engine/A.h"})["hookSpecificOutput"]["permissionDecisionReason"])

    def test_symbol_tool_unlocks_only_listed_files(self):
        self.post("mcp__codegraph__codegraph_explore", {"query": "Widget draw"})   # 질의에 적은 이름
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Widget.h"}))
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Widget.cpp"}))
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Other.h"}))
        tool_policy.ToolPolicy({"hook_event_name": "PostToolUse", "session_id": "t", "tool_name": "mcp__codegraph__codegraph_explore", "tool_input": {"query": "x"},
                                "tool_response": {"content": [{"text": "File: Source/Engine/Other.h\n12\tint a;"}]}}).on_post_tool_use()   # 응답에 나온 파일
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Other.h"}))
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Third.h"}))

    def test_text_search_outside_source_is_allowed(self):
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Scripts/lint"}))
        self.assertIsNotNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}))
        self.post("mcp__codegraph__codegraph_explore", {"query": "x"})
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}))

    def test_editor_ui_needs_ponytail(self):
        target = {"file_path": "D:/P/Source/Editor/Panels/X.cpp"}
        self.assertIn("ponytail", self.pre("Edit", target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.post("Skill", {"skill": "ponytail"})
        self.post("Skill", {"skill": "humanizer"})
        self.assertIn("doc-cppstyle-before-cpp", self.pre("Edit", target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.read_docs("CppStyle")
        self.assertIn("doc-editorui-before-editor", self.pre("Edit", target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.read_docs("EditorUI")
        self.assertIsNone(self.pre("Edit", target))

    def test_comments_and_commits_need_the_writing_skill(self):
        self.post("Skill", {"skill": "ponytail"})
        self.read_docs("CppStyle")
        self.assertIn("humanizer", self.pre("Edit", {"file_path": "D:/P/Source/Core/A.h"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNotNone(self.pre("Bash", {"command": "git commit -q -F msg.txt"}))
        self.assertIsNotNone(self.pre("Bash", {"command": "git -C D:/P/LT-wt/x commit -m a"}))
        self.assertIsNone(self.pre("Bash", {"command": "git commit-tree abc"}))
        self.assertIn("humanizer", self.pre("Edit", {"file_path": "D:/P/docs/NEXT.md"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(self.pre("Write", {"file_path": "C:/Users/u/AppData/Local/Temp/claude/x/scratchpad/reports/a.md"}))   # 저장소 밖 .md 는 걸리지 않는다
        self.post("Skill", {"skill": "humanizer"})
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/Source/Core/A.h"}))
        self.assertIsNone(self.pre("Bash", {"command": "git commit -q -F msg.txt"}))

    def test_push_needs_preflight_and_other_commands_pass(self):
        self.assertIsNotNone(self.pre("Bash", {"command": "git push origin abc:main"}))
        self.assertIsNotNone(self.pre("Bash", {"command": "bash Scripts/verify/preflight.sh --dry-run"}))
        self.assertIsNone(self.pre("Bash", {"command": "git status"}))
        self.post("Skill", {"skill": "humanizer"})
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/docs/NEXT.md"}))

    def test_context_reset_clears_skill_markers(self):
        """요약 · 재개 뒤에는 스킬을 다시 부르고, 하위 에이전트는 시작 때 써야 할 것을 받는다."""
        target = {"file_path": "D:/P/Scripts/a.py"}
        for event in ("PostCompact", "SubagentStart"):
            self.post("Skill", {"skill": "ponytail"})
            self.post("Skill", {"skill": "humanizer"})
            self.read_docs("NamingCpp")
            self.assertIsNone(self.pre("Edit", target))
            policy = tool_policy.ToolPolicy({"hook_event_name": event, "session_id": "t"})
            if event == "SubagentStart":
                self.assertIn("codegraph_explore", policy.on_agent_start()["hookSpecificOutput"]["additionalContext"])
            else:
                policy.clear_skill_markers()
            self.assertIsNotNone(self.pre("Edit", target), event)

    def test_merge_agent_and_test_code_rules(self):
        for tool, tool_input, rule in (("Bash", {"command": "git -C D:/P merge --no-ff w-x"}, "review-before-integrating-worker"),
                                       ("Agent", {"prompt": "x"}, "agent-dispatch-before-agent"),
                                       ("Bash", {"command": "py -3 -m Scripts move-asset a b"}, "migration-skill-before-moving"),
                                       ("Read", {"file_path": "D:/P/Test/Unit/Core/TestA.cpp"}, "codegraph-before-reading-source-file")):
            self.assertIn(rule, self.pre(tool, tool_input)["hookSpecificOutput"]["permissionDecisionReason"], rule)
        self.assertIsNone(self.pre("Bash", {"command": "git merge-base main w-x"}))
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Test/Integration/Scenario/README.md"}))

    def test_hook_call_latency_is_reported(self):
        """통과하는 Bash 호출 하나의 지연(20 번의 p95)을 찍고 예산(Config/Dev/Verify.json 의 _hookBudgetMilliseconds)을 넘으면 경고한다. 기계 · 부하마다 달라
        판정은 바꾸지 않는다. 넘으면 `-X importtime` 으로 판정 경로에 re · json 이 다시 들어왔는지 본다(tool_policy 머리 주석)."""
        here = os.path.dirname(os.path.abspath(__file__))
        budget = read_verify_number("_hookBudgetMilliseconds")
        payload = json.dumps({"hook_event_name": "PreToolUse", "session_id": "latency-test", "tool_name": "Bash", "tool_input": {"command": "git status"}}).encode()
        list_milliseconds = []
        for _ in range(20):
            started = time.perf_counter()
            subprocess.run([sys.executable, "-I", "-S", os.path.join(here, "run_tool_policy.py")], input=payload, capture_output=True, check=True)
            list_milliseconds.append((time.perf_counter() - started) * 1000.0)
        p95 = sorted(list_milliseconds)[18]
        print(f"\n[tool-policy] 훅 호출 p95 {p95:.0f} ms (예산 {budget} ms){' - 경고: 예산을 넘었다' if p95 > budget else ''}")
        self.assertGreater(p95, 0.0)

    def test_json_without_the_json_package_matches_json(self):
        value = {"a": [1, 2.5, None, True, False, "줄\n\"따옴표\"\t\\"], "b": {"c": 1.7e9, "d": ""}, "e": -3}
        self.assertEqual(json.loads(tool_policy.dump_json(value)), value)
        self.assertEqual(tool_policy.parse_json(" \n" + json.dumps(value, ensure_ascii=False)), value)
        self.assertRaises(ValueError, tool_policy.parse_json, "")

    def test_rule_cache_is_rebuilt_when_a_table_changes(self):
        tool_policy.RuleTable()
        cache_path = tool_policy.RuleTable.cache_path()
        self.assertIsNotNone(tool_policy.RuleTable.read_cache(cache_path))
        status = os.stat(tool_policy.RULES_PATH)
        os.utime(tool_policy.RULES_PATH, ns=(status.st_atime_ns, status.st_mtime_ns + 1000))
        try:
            self.assertIsNone(tool_policy.RuleTable.read_cache(cache_path))
        finally:
            os.utime(tool_policy.RULES_PATH, ns=(status.st_atime_ns, status.st_mtime_ns))

    def test_tool_rules_anchor_on_the_command_position(self):
        for command in ("py -3 -m Scripts linux-verify all", "cd x && py -3 Scripts/verify/linux_verify.py chain a", "python3 Scripts/verify/linux_verify.py build"):
            self.assertIn("linux-verify-before-linux", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])
        for command in ("git -C D:/P push origin abc:main", "cd x && bash Scripts/verify/preflight.sh --no-linux"):
            self.assertIn("preflight-before-push", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])
        for command in ("git show HEAD:Scripts/verify/preflight.sh", "git log --oneline -- Scripts/verify/linux_verify.py"):
            self.assertIsNone(self.pre("Bash", {"command": command}))

    def test_pipe_after_preflight_is_refused(self):
        """파이프로 띄운 preflight 는 작업을 멈춰도 본체 · App.exe 가 남는다 — 스킬을 불렀어도 거절하고, 리다이렉트는 둔다."""
        self.post("Skill", {"skill": "preflight"})
        for command in ("bash Scripts/verify/preflight.sh --no-linux | tail -40", "bash Scripts/verify/preflight.sh --no-linux 2>&1 | tee build/p.log",
                        "cd D:/P && bash Scripts/verify/preflight.sh --dry-run |& tail", "bash Scripts/verify/preflight.sh --dry-run 2>&1|grep OK"):
            self.assertIn("no-piped-preflight", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        for command in ("bash Scripts/verify/preflight.sh --no-linux > build/p.log 2>&1", "bash Scripts/verify/preflight.sh --dry-run &> build/p.log",
                        "bash Scripts/verify/preflight.sh --dry-run || echo failed", "git show HEAD:Scripts/verify/preflight.sh | head -3",
                        "bash Scripts/verify/preflight.sh --dry-run > a.log 2>&1; tail -3 a.log | grep OK"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_shell_background_preflight_is_refused(self):
        """셸 `&` 로 띄운 preflight 는 셸이 먼저 끝나 완료 알림이 오지 않고 본체가 고아로 남는다. 거절하고, `&&` · `2>&1` · `>&` · `&>` 는 둔다."""
        self.post("Skill", {"skill": "preflight"})
        for command in ("bash Scripts/verify/preflight.sh --no-linux > build/p.log 2>&1 &", "bash Scripts/verify/preflight.sh --no-linux &",
                        "(cd D:/P && bash Scripts/verify/preflight.sh --no-linux > p.log 2>&1) &", "bash Scripts/verify/preflight.sh >&p.log & echo started",
                        "cd D:/P && bash Scripts/verify/preflight.sh --dry-run >& p.log &"):
            self.assertIn("no-piped-preflight", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        for command in ("bash Scripts/verify/preflight.sh --dry-run && echo ok", "cd D:/P && bash Scripts/verify/preflight.sh --no-linux > p.log 2>&1",
                        "bash Scripts/verify/preflight.sh --dry-run >& p.log", "bash Scripts/verify/preflight.sh --dry-run >&2",
                        "bash Scripts/verify/preflight.sh --dry-run &> p.log && tail -3 p.log"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_shell_code_exploration_is_refused(self):
        """셸로 파일을 읽거나 찾는 명령은 거절하고, 실행 결과를 거르는 파이프 · Git 하위 명령 · 코드 인텔리전스 CLI 는 둔다(사용자 결정 2026-11-27)."""
        for tool, command in (("Bash", "grep -rn foo Source"), ("Bash", "cd x && cat a.h"), ("Bash", "git grep -n foo"), ("Bash", "git -C D:/P grep foo"),
                              ("Bash", "sed -i 's/a/b/' Source/A.h"), ("Bash", "ls; find . -name '*.h'"), ("Bash", "ls | xargs grep foo"),
                              ("Bash", "cat > msg.txt <<'EOF'\nx\nEOF"), ("PowerShell", "Select-String -Path a.h -Pattern x"), ("Monitor", "awk '{print}' a.log")):
            self.assertIn("no-shell-code-exploration", self.pre(tool, {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        for command in ("ctest -R foo | grep Passed", "git log --grep stash", "git cat-file -p HEAD", "git gc", "codegraph query Foo",
                        "cmake --build --preset Ninja-Release 2>&1 | tail -3 | sed -n 1p"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_text_search_needs_symbol_tool_first(self):
        self.assertIn("code-intel-before-grep", self.pre("Grep", {"pattern": "Foo", "path": "D:/P/Source/Engine"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(self.pre("Grep", {"pattern": "Foo", "path": "D:/P/docs"}))
        self.post("mcp__codegraph__codegraph_explore", {"query": "Foo"})
        self.assertIsNone(self.pre("Grep", {"pattern": "Foo", "path": "D:/P/Source/Engine"}))
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/A.h"}))   # 파일마다 판정

    def test_call_graph_tool_marks_reading_source(self):
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/A.h"}))
        self.post("mcp__codegraph__codegraph_callers", {"symbol": "A"})
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/A.h"}))
        self.assertIsNone(self.pre("Grep", {"pattern": "Foo", "path": "D:/P/Source"}))

    def test_polling_loop_is_refused(self):
        for command in ('until grep -q "x" f; do sleep 5; done; cat f', "until ! tasklist | grep -q git; do :; done", "while true; do sleep 1; done"):
            self.assertIn("no-polling-wait", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])

    def test_orphan_commands_are_refused(self):
        for tool, command, rule in (("Monitor", "tail -n +1 -F a.log | grep --line-buffered x", "no-endless-follow"), ("Bash", "tail -f a.log", "no-endless-follow"),
                                    ("PowerShell", "Get-Content a.log -Wait", "no-endless-follow"), ("Bash", "(timeout 115 py -3 leaf.py | tail -2)", "no-timeout-python"),
                                    ("Bash", "py -3 a.py; cat > /dev/null; grep x f", "no-stdin-wait")):
            self.assertIn(rule, self.pre(tool, {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])
        for command in ("tail -60 a.log | cut -c1-300", "tail -n 5 Full.log", "x | tail -2; rm -f b", "timeout 60 ./App.exe", "echo x | cat > /dev/null"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_build_only_in_main_tree(self):
        for command in ("cd D:/P/.claude/worktrees/work-e10 && cmake --build --preset Ninja-Debug", "cmake --preset Ninja-Debug -S .claude/worktrees/x",
                        "cd D:/Projects/Personal/LT-wt/agentcfg && cmake --build --preset Ninja-Release"):
            self.assertIn("one-build-in-main-tree", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])
        for command in ("cmake --build --preset Ninja-Debug", "git -C .claude/worktrees/x log", "cd build/Ninja-Debug && ctest -R foo"):
            self.assertIsNone(self.pre("Bash", {"command": command}))

    def test_any_of_requirement(self):
        target = {"file_path": "D:/P/Source/Engine/Graphics/RHI/Vulkan/V.cpp"}
        self.read_docs("CppStyle", "Rendering")
        self.post("Skill", {"skill": "ponytail"})
        self.post("Skill", {"skill": "humanizer"})
        self.assertIsNotNone(self.pre("Edit", target))
        self.post("mcp__plugin_context7_context7__query-docs", {})
        self.assertIsNotNone(self.pre("Edit", target))
        self.post("Skill", {"skill": "source-driven-development"})
        self.assertIsNone(self.pre("Edit", target))

    def test_forbidden_commands_and_generated_files(self):
        refused = {
            "no-git-stash": [("Bash", {"command": "git stash"}), ("Bash", {"command": "cd x && git -C D:/P stash pop"}), ("PowerShell", {"command": "git stash push -m a"})],
            "move-with-tools": [("Bash", {"command": "git mv Source/Engine/A.h Source/Engine/B/A.h"}), ("Bash", {"command": "git mv Content/game/a.png Content/game/b.png"})],
            "no-hand-edit-generated": [("Edit", {"file_path": "D:/P/Content/game/testbed/materials/matgraph/layered_stone.gen.material"}),
                                       ("Write", {"file_path": "D:/P/Content/shaders/matgraph/x_1a2b.hlsl"}),
                                       ("Edit", {"file_path": r"D:\P\Config\Dev\AssetReferenceFields.generated.json"})],
            "no-hand-edit-lint-baseline": [("Edit", {"file_path": "D:/P/Config/Rules/Lint/MagicLiteralsBaseline.json"}),
                                           ("Write", {"file_path": "D:/P/Config/Rules/Lint/NamingWordsBaseline.json"})],
            "no-banned-header-name": [("Write", {"file_path": "D:/P/Source/Engine/Audio/AudioTypes.h"}), ("Write", {"file_path": "D:/P/Source/Engine/X/LiveReloadWatch.h"})],
            "no-per-folder-constants-header": [("Write", {"file_path": "D:/P/Source/Engine/Audio/AudioConstants.h"})],
        }
        self.post("Skill", {"skill": "ponytail"})
        self.post("Skill", {"skill": "humanizer"})
        self.read_docs("CppStyle", "FolderLayout", "Rendering", "NamingCpp")
        for name, calls in refused.items():
            for tool, tool_input in calls:
                self.assertIn(name, self.pre(tool, tool_input)["hookSpecificOutput"]["permissionDecisionReason"], (tool, tool_input))
        self.post("Skill", {"skill": "security-and-hardening"})   # 온라인 키트 경로의 다른 규칙을 채운다
        for tool, tool_input in (("Bash", {"command": "git log --grep stash"}), ("Bash", {"command": "git mv docs/a.md docs/b.md"}),
                                 ("Edit", {"file_path": "D:/P/Content/game/testbed/materials/matgraph/layered_stone.matgraph.xml"}),
                                 ("Edit", {"file_path": "D:/P/Config/Dev/AssetReferenceFields.json"}),
                                 ("Write", {"file_path": "D:/P/Source/Core/Base/Constants.h"}),
                                 ("Edit", {"file_path": "D:/P/Source/Engine/Audio/AudioConstants.h"}),
                                 ("Write", {"file_path": "D:/P/Source/Engine/Audio/TypeRegistry.h"}), ("Write", {"file_path": "D:/P/Source/Engine/X/LiveOpsReload.h"}),
                                 ("Write", {"file_path": "D:/P/Source/Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h"}),
                                 ("Write", {"file_path": os.path.join(tool_policy.PROJECT_ROOT, "Source/Game/Framework/Runtime/Online/Ledger/LedgerTypes.h")}),  # 있는 파일은 다시 써도 된다. 경로는 move-source 가 고치게 한 글로 적는다
                                 ("Edit", {"file_path": "D:/P/Source/Engine/Audio/AudioTypes.h"})):
            self.assertIsNone(self.pre(tool, tool_input), (tool, tool_input))

    def test_rule_documents_are_required_by_path(self):
        """경로로 정해지는 규칙 문서(AGENTS.md 표)는 그 경로를 고치기 전에 Read 해야 한다. 절만 읽어도 되고, 자동 요약 뒤에는 다시 읽는다(사용자 2026-12-12)."""
        self.post("Skill", {"skill": "ponytail"})
        self.post("Skill", {"skill": "humanizer"})
        for tool_input, rule in (({"file_path": "D:/P/Source/Core/A.h"}, "doc-cppstyle-before-cpp"), ({"file_path": "D:/P/Scripts/lint/a.py"}, "doc-naming-before-scripts"),
                                 ({"file_path": "D:/P/Content/shaders/a.hlsl"}, "doc-naming-before-scripts"), ({"file_path": "D:/P/Test/Unit/Core/TestA.cpp"}, "doc-cppstyle-before-cpp"),
                                 ({"file_path": "D:/P/Content/engine/automation/editor/uicapture.scenario.xml"}, "doc-testing-before-tests")):
            self.assertIn(rule, self.pre("Edit", tool_input)["hookSpecificOutput"]["permissionDecisionReason"], tool_input)
        self.assertIn("doc-folderlayout-before-new-file", self.pre("Write", {"file_path": "D:/P/Config/New.json"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.post("Read", {"file_path": "D:\\P\\docs\\agents\\CppStyle.md", "offset": 100, "limit": 20})
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/Source/Core/A.h"}))
        self.read_docs("NamingCpp", "Rendering", "Testing", "FolderLayout")
        for tool, path in (("Edit", "D:/P/Scripts/lint/a.py"), ("Edit", "D:/P/Content/shaders/a.hlsl"), ("Edit", "D:/P/Test/Unit/Core/TestA.cpp"), ("Write", "D:/P/Config/New.json")):
            self.assertIsNone(self.pre(tool, {"file_path": path}), path)
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/docs/NEXT.md"}))   # 문서 표에 없는 경로
        tool_policy.ToolPolicy({"hook_event_name": "PostCompact", "session_id": "t"}).clear_skill_markers()
        self.post("Skill", {"skill": "ponytail"})
        self.post("Skill", {"skill": "humanizer"})
        self.assertIn("doc-cppstyle-before-cpp", self.pre("Edit", {"file_path": "D:/P/Source/Core/A.h"})["hookSpecificOutput"]["permissionDecisionReason"])

    def test_debugger_escape_is_refused(self):
        """MCP 디버거(mcp-windbg)의 명령은 셸 훅을 비켜 간다. 외부 실행 · 붙기 · 확장 · 스크립트 읽기 · 파일 쓰기는 대소문자 · `;` 뒤 이어 쓰기까지 거절한다."""
        for tool in ("mcp__mcp-windbg__run_cdb_command", "mcp__mcp-windbg__run_kd_command"):
            for command in (".shell dir", "kb; .SHELL -ci \"k\" calc", "!!dir", ".create notepad.exe", ".attach 0n1234", ".load C:/x.dll", ".loadby sos clr",
                            ".scriptload a.js", ".scriptrun a.js", ".writemem C:/a.bin 0 L10", ".dump /ma C:/a.dmp", ".logopen C:/a.log", "$<C:/a.txt",
                            "$$>a<C:/a.txt arg", "$$><C:/a.txt", "j 1 '.shell dir'; kb"):
                self.assertIn("no-debugger-escape", self.pre(tool, {"session_id": "s", "command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
            for command in ("~*k", "!analyze -v", "!locks", "kb", "lm", ".reload /f", "dt sw!Foo", ".frame 3", ".ecxr"):
                self.assertIsNone(self.pre(tool, {"session_id": "s", "command": command}), command)


class RuleTableHeadTest(unittest.TestCase):
    """훅 규칙 표도 저장소 표와 같은 머리(`_comment` + `_` 접두 camelCase 칸 키)다. 훅은 표준 라이브러리만 쓰므로 머리 확인은 이 테스트가 한다."""

    def test_hook_tables_have_the_table_head(self):
        for name in ("HookRules.json", "ToolPolicyRules.json"):
            require_table(Path(__file__).with_name(name))


    def test_rules_point_at_existing_skills_and_scripts(self):
        """없는 스킬 · 스크립트를 가리키는 규칙은 영영 안 걸리거나(스크립트) 영영 못 푼다(스킬)."""
        root = Path(__file__).resolve().parents[2]
        rules = json.loads(Path(__file__).with_name("ToolPolicyRules.json").read_text(encoding="utf-8"))["_rules"]
        for rule in rules:
            for marker in rule["requiresAny"]:
                if marker.startswith("skill:"):
                    self.assertTrue((root / ".claude" / "skills" / marker[len("skill:"):] / "SKILL.md").is_file(), (rule["name"], marker))
            for stem, extension in re.findall(r"(\w+)\\\.(sh|py)\b", rule.get("shell", "")):
                self.assertTrue(any((root / "Scripts").rglob(f"{stem}.{extension}")), (rule["name"], f"{stem}.{extension}"))

    def test_required_documents_are_in_the_agents_index(self):
        """규칙이 요구하는 문서(doc:<이름>)는 docs/agents 에 있고 AGENTS.md 표가 가리킨다 — 둘이 어긋나면 훅이 없는 문서를 요구하거나 표가 강제를 모른다."""
        root = Path(__file__).resolve().parents[2]
        rules = json.loads(Path(__file__).with_name("ToolPolicyRules.json").read_text(encoding="utf-8"))["_rules"]
        index = (root / "AGENTS.md").read_text(encoding="utf-8")
        names = {marker[len("doc:"):] for rule in rules for marker in rule["requiresAny"] if marker.startswith("doc:")}
        self.assertTrue(names)
        for name in names:
            self.assertTrue((root / "docs" / "agents" / f"{name}.md").is_file(), name)
            self.assertIn(f"(docs/agents/{name}.md)", index, name)


class AgentDispatchTest(unittest.TestCase):
    """agent_prompt_check: 작업 종류 표에 맞는 종류 · 모델 · effort 만 받는다."""

    def setUp(self):
        import agent_prompt_check
        self.check = agent_prompt_check.check
        with open(agent_prompt_check.RULES_PATH, encoding="utf-8") as file:
            self.rules = json.load(file)["_agentPrompt"]

    def test_read_only_kind_needs_only_matching_choice(self):
        call = {"subagent_type": "Explore", "model": "haiku", "effort": "low", "prompt": "작업 종류: find\nX 를 찾는다"}
        self.assertIsNone(self.check(call, self.rules))
        self.assertIn("model", self.check({**call, "model": "opus"}, self.rules))
        self.assertIn("effort", self.check({**call, "effort": None}, self.rules))

    def test_missing_or_unknown_kind_is_refused(self):
        self.assertIn("작업 종류", self.check({"subagent_type": "Explore", "prompt": "찾는다"}, self.rules))
        self.assertIn("작업 종류", self.check({"prompt": "작업 종류: whatever"}, self.rules))

    def test_editing_kind_also_needs_the_required_text(self):
        call = {"model": "opus", "effort": "high", "prompt": "작업 종류: implement\n고친다"}
        self.assertIn("빠진 것", self.check(call, self.rules))

    def test_script_run_kind_needs_its_own_text(self):
        common = ("C++17 만 쓴다. 빌드 금지. 새 린트 규칙 금지. 한국어. 커밋은 원인/조치/결과. "
                  "docs 에는 계획 · 할 일 · 규칙만. NEXT: … 끝. 헤더 포함 상한 · 기준선 표를 올리지 않는다. 따로 둘 근거는 둘뿐이다. 정본은 CommonStructures 에서 먼저 찾는다. 남은 것은 커밋 본문 끝에 적는다.")
        call = {"model": "haiku", "effort": "low", "prompt": "작업 종류: script-run\n" + common}
        self.assertIn("돌릴 명령", self.check(call, self.rules))
        own = " 돌릴 명령 목록과 차례는 아래와 같다. 기대와 다르면 멈추고 보고한다. 손 편집 금지."
        self.assertIsNone(self.check({**call, "prompt": call["prompt"] + own}, self.rules))
        self.assertIn("model", self.check({**call, "model": "sonnet", "prompt": call["prompt"] + own}, self.rules))

    def test_fixed_output_constraint_is_refused(self):
        common = ("작업 종류: implement\nC++17 만 쓴다. 빌드 금지. 새 린트 규칙 금지. 한국어. 커밋은 원인/조치/결과. "
                  "docs 에는 계획 · 할 일 · 규칙만. NEXT: … 끝. 헤더 포함 상한 · 기준선 표를 올리지 않는다. 따로 둘 근거는 둘뿐이다. 정본은 CommonStructures 에서 먼저 찾는다. 남은 것은 커밋 본문 끝에 적는다.")
        call = {"model": "opus", "effort": "high", "prompt": common}
        self.assertIsNone(self.check(call, self.rules))
        frozen = {**call, "prompt": common + " 출력 형식 · 보고 JSON 칸은 바꾸지 않는다."}
        self.assertIn("넣으면 안 되는 것", self.check(frozen, self.rules))
        allowed = {**call, "prompt": frozen["prompt"] + " 차이가 결함이면 옳은 쪽으로 맞춰 합친다."}
        self.assertIsNone(self.check(allowed, self.rules))
        self.assertIsNone(self.check({**call, "prompt": common + " 동작은 바꾸지 않는다."}, self.rules))

    def test_inherited_call_and_refused_isolation(self):
        self.assertIsNone(self.check({"subagent_type": "fork", "prompt": "이어서"}, self.rules))
        self.assertIsNotNone(self.check({"subagent_type": "fork", "isolation": "worktree", "prompt": "x"}, self.rules))


if __name__ == "__main__":
    unittest.main()
