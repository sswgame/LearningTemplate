"""훅 진입점(hook_policy) 판정 테스트: py -3 .claude/hooks/test_tool_policy.py"""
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
import hook_policy  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "Scripts"))
from common.config_file import require_table  # noqa: E402  표 머리 확인은 Scripts 의 한 곳
from common.verify_config import read_verify_number  # noqa: E402  Verify.json 읽기는 Scripts 의 한 곳
from common.project_paths import get_project_root  # noqa: E402


class ToolPolicyTest(unittest.TestCase):
    def setUp(self):
        hook_policy.STATE_DIR = tempfile.mkdtemp()

    @staticmethod
    def pre(tool, tool_input):
        return hook_policy.ToolPolicy({"hook_event_name": "PreToolUse", "session_id": "t", "tool_name": tool, "tool_input": tool_input}).on_pre_tool_use()

    @staticmethod
    def post(tool, tool_input):
        hook_policy.ToolPolicy({"hook_event_name": "PostToolUse", "session_id": "t", "tool_name": tool, "tool_input": tool_input}).on_post_tool_use()

    def find_refusal(self, tool, tool_input):
        """거절 글입니다. 통과면 빈 글이라 `assertIn` 이 명령과 함께 진다."""
        decision = self.pre(tool, tool_input)
        return decision["hookSpecificOutput"]["permissionDecisionReason"] if decision else ""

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
        hook_policy.ToolPolicy({"hook_event_name": "PostToolUse", "session_id": "t", "tool_name": "mcp__codegraph__codegraph_explore", "tool_input": {"query": "x"},
                                "tool_response": {"content": [{"text": "File: Source/Engine/Other.h\n12\tint a;"}]}}).on_post_tool_use()   # 응답에 나온 파일
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Other.h"}))
        self.assertIsNotNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Third.h"}))

    def test_cursor_tool_names_unlock_source_reads(self):
        policy = hook_policy.ToolPolicy({
            "hook_event_name": "postToolUse",
            "conversation_id": "t",
            "tool_name": "Shell",
            "tool_input": {"command": "codegraph query Widget --path Source/Engine"},
            "tool_output": "File: Source/Engine/Widget.h\n12\tclass Widget;",
        })
        policy.on_post_tool_use()
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Widget.h"}))
        self.assertIsNone(self.pre("Grep", {"pattern": "Widget", "path": "D:/P/Source/Engine"}))

        mcp_policy = hook_policy.ToolPolicy({
            "hook_event_name": "postToolUse",
            "conversation_id": "t",
            "tool_name": "MCP:codegraph_explore",
            "tool_input": {"query": "Other"},
            "tool_output": "File: Source/Engine/Other.h",
        })
        mcp_policy.on_post_tool_use()
        self.assertIsNone(self.pre("Read", {"file_path": "D:/P/Source/Engine/Other.h"}))

        debugger_policy = hook_policy.ToolPolicy({
            "tool_name": "MCP:run_cdb_command",
            "tool_input": {"command": ".shell dir"},
        })
        refusal = debugger_policy.on_pre_tool_use()
        self.assertIn("no-debugger-escape", refusal["hookSpecificOutput"]["permissionDecisionReason"])

    def test_cursor_pre_tool_event_and_shell_alias_are_supported(self):
        here = os.path.dirname(os.path.abspath(__file__))
        payload = json.dumps({
            "hook_event_name": "preToolUse",
            "conversation_id": "cursor-test",
            "tool_name": "Shell",
            "tool_input": {"command": "git push origin abc:main"},
        }).encode()
        completed = subprocess.run(
            [sys.executable, "-I", "-S", os.path.join(here, "hook_entry.py")],
            input=payload,
            capture_output=True,
            check=True,
        )
        decision = json.loads(completed.stdout)["hookSpecificOutput"]
        self.assertEqual(decision["permissionDecision"], "deny")
        self.assertIn("preflight-before-push", decision["permissionDecisionReason"])

    def test_text_search_outside_source_is_allowed(self):
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Scripts/lint"}))
        self.assertIsNotNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}))
        self.assertIsNotNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core", "glob": "*.h"}))
        self.assertIsNotNone(self.pre("Grep", {"pattern": "a\\.json", "path": "D:/P/Source/Core"}))   # 찾을 글은 경로가 아니다
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Game/Hub.online.json"}))
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Game", "glob": "*.json"}))
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Game", "type": "json"}))
        self.assertIsNotNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Game", "type": "cpp"}))
        self.assertIsNone(self.pre("Glob", {"pattern": "**/*.online.json", "path": "D:/P/Source/Game"}))
        self.assertIsNotNone(self.pre("Glob", {"pattern": "**/*.cpp", "path": "D:/P/Source/Game"}))
        self.post("mcp__codegraph__codegraph_explore", {"query": "x"})
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}))

    def test_editor_ui_needs_ponytail(self):
        target = {"file_path": "D:/P/Source/Editor/Panels/X.cpp"}
        self.assertIn("ponytail", self.pre("Edit", target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.post("Skill", {"skill": "ponytail"})
        self.assertIn("doc-cppstyle-before-cpp", self.pre("Edit", target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.read_docs("CppStyle")
        self.assertIn("doc-editorui-before-editor", self.pre("Edit", target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.read_docs("EditorUI")
        self.assertIsNone(self.pre("Edit", target))

    def test_comments_and_commits_need_the_writing_skill(self):
        """코드 편집 · 주석 · .md · 커밋 메시지는 스킬 하나(ponytail, 글 버릇 목록 포함)를 요구한다. 같은 끝 이름의 플러그인 스킬은 저장소 규칙을 풀지 않는다."""
        self.read_docs("CppStyle")
        self.assertIn("ponytail-before-writing", self.find_refusal("Edit", {"file_path": "D:/P/Source/Core/A.h"}))
        self.assertIsNotNone(self.pre("Bash", {"command": "git commit -q -F msg.txt"}))
        self.assertIsNotNone(self.pre("Bash", {"command": "git -C D:/P/LT-wt/x commit -m a"}))
        self.assertIsNone(self.pre("Bash", {"command": "git commit-tree abc"}))
        self.assertIn("ponytail-before-writing", self.find_refusal("Edit", {"file_path": "D:/P/docs/NEXT.md"}))
        self.assertIsNone(self.pre("Write", {"file_path": "C:/Users/u/AppData/Local/Temp/claude/x/scratchpad/reports/a.md"}))   # 저장소 밖 .md 는 걸리지 않는다
        self.post("Skill", {"skill": "humanizer:humanizer"})   # 플러그인 판(영어 목록)은 저장소 판이 아니다
        self.post("Skill", {"skill": "superpowers:ponytail"})
        self.assertIn("ponytail-before-writing", self.find_refusal("Bash", {"command": "git commit -q -F msg.txt"}))
        self.post("Skill", {"skill": "ponytail"})
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/Source/Core/A.h"}))
        self.assertIsNone(self.pre("Bash", {"command": "git commit -q -F msg.txt"}))

    def test_push_needs_preflight_and_other_commands_pass(self):
        self.assertIsNotNone(self.pre("Bash", {"command": "git push origin abc:main"}))
        self.assertIsNotNone(self.pre("Bash", {"command": "bash Scripts/verify/preflight/preflight.sh --dry-run"}))
        self.assertIsNone(self.pre("Bash", {"command": "git status"}))
        self.post("Skill", {"skill": "ponytail"})
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/docs/NEXT.md"}))

    def test_explicit_push_bypass_applies_to_one_push(self):
        self.read_docs("Integration")
        bypass = "git -c sw.skip-preflight=true push origin abc:main"
        self.assertEqual(self.find_refusal("Bash", {"command": bypass}), "")
        self.assertEqual(self.find_refusal("PowerShell", {"command": bypass}), "")
        self.assertIn("preflight-before-push", self.find_refusal("Bash", {"command": "git -c sw.skip-preflight=false push origin abc:main"}))
        self.assertIn("preflight-before-push", self.find_refusal("Bash", {"command": bypass + "; ctest -R smoke"}))
        self.assertIn("preflight-before-push", self.find_refusal("Bash", {"command": "git push origin abc:main"}))

    def test_context_reset_clears_skill_markers(self):
        """요약 · 재개 뒤에는 스킬을 다시 부르고, 하위 에이전트는 시작 때 써야 할 것을 받는다."""
        target = {"file_path": "D:/P/Scripts/a.py"}
        for event in ("PreCompact", "SubagentStart"):
            self.post("Skill", {"skill": "ponytail"})
            self.read_docs("NamingCpp")
            self.assertIsNone(self.pre("Edit", target))
            policy = hook_policy.ToolPolicy({"hook_event_name": event, "session_id": "t"})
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
        # CodeGraph 가 색인하지 않는 Source 의 데이터 파일은 그래프로 풀 길이 없으니 막지 않는다
        for path in ("D:/P/Source/Game/Samples/Hub/Online/Hub.online.json", "D:/P/Source/Engine/CMakeLists.txt"):
            self.assertIsNone(self.pre("Read", {"file_path": path}), path)
        self.assertIn("codegraph-before-reading-source-file", self.find_refusal("Read", {"file_path": "D:/P/Source/Engine/Net/Network/A.inl"}))

    def test_hook_call_latency_is_reported(self):
        """통과하는 Bash 호출 하나의 지연(20 번의 p95)을 찍고 예산(Config/Dev/Verify.json 의 _hookBudgetMilliseconds)을 넘으면 경고한다. 기계 · 부하마다 달라
        판정은 바꾸지 않는다. 넘으면 `-X importtime` 으로 판정 경로에 re · json 이 다시 들어왔는지 본다(hook_policy 머리 주석)."""
        here = os.path.dirname(os.path.abspath(__file__))
        budget = read_verify_number("_hookBudgetMilliseconds")
        payload = json.dumps({"hook_event_name": "PreToolUse", "session_id": "latency-test", "tool_name": "Bash", "tool_input": {"command": "git status"}}).encode()
        list_milliseconds = []
        for _ in range(20):
            started = time.perf_counter()
            subprocess.run([sys.executable, "-I", "-S", os.path.join(here, "hook_entry.py")], input=payload, capture_output=True, check=True)
            list_milliseconds.append((time.perf_counter() - started) * 1000.0)
        p95 = sorted(list_milliseconds)[18]
        print(f"\n[tool-policy] 훅 호출 p95 {p95:.0f} ms (예산 {budget} ms){' - 경고: 예산을 넘었다' if p95 > budget else ''}")
        self.assertGreater(p95, 0.0)

    def test_json_without_the_json_package_matches_json(self):
        value = {"a": [1, 2.5, None, True, False, "줄\n\"따옴표\"\t\\"], "b": {"c": 1.7e9, "d": ""}, "e": -3}
        self.assertEqual(json.loads(hook_policy.dump_json(value)), value)
        self.assertEqual(hook_policy.parse_json(" \n" + json.dumps(value, ensure_ascii=False)), value)
        self.assertRaises(ValueError, hook_policy.parse_json, "")

    def test_rule_cache_is_rebuilt_when_a_table_changes(self):
        hook_policy.RuleTable()
        cache_path = hook_policy.RuleTable.cache_path()
        self.assertIsNotNone(hook_policy.RuleTable.read_cache(cache_path))
        status = os.stat(hook_policy.RULES_PATH)
        os.utime(hook_policy.RULES_PATH, ns=(status.st_atime_ns, status.st_mtime_ns + 1000))
        try:
            self.assertIsNone(hook_policy.RuleTable.read_cache(cache_path))
        finally:
            os.utime(hook_policy.RULES_PATH, ns=(status.st_atime_ns, status.st_mtime_ns))

    def test_tool_rules_anchor_on_the_command_position(self):
        for command in ("py -3 -m Scripts linux-verify all", "cd x && py -3 Scripts/verify/platform/linux_verify.py chain a", "python3 Scripts/verify/platform/linux_verify.py build"):
            self.assertIn("linux-verify-before-linux", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])
        for command in ("git -C D:/P push origin abc:main", "cd x && bash Scripts/verify/preflight/preflight.sh --no-linux"):
            self.assertIn("preflight-before-push", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"])
        for command in ("git show HEAD:Scripts/verify/preflight/preflight.sh", "git log --oneline -- Scripts/verify/platform/linux_verify.py"):
            self.assertIsNone(self.pre("Bash", {"command": command}))

    def test_skill_rules_cover_every_entry_command(self):
        """스킬마다 규칙이 있어도 입구 명령이 빠지면 새는 것이다: `-m Scripts preflight` · `ctest` · `scenario-bisect` · `move-asset` 도 그 스킬을 먼저 부르게 한다."""
        for command, rule in (("py -3 -m Scripts preflight --from gpu-release", "preflight-before-push"), ("cd build/Ninja-Release && ctest -R Net", "preflight-before-push"),
                              ("py -3 -m Scripts scenario-bisect editor --rerun-failed", "scenario-debug-before-manual-scenario"),
                              ("py -3 -m Scripts move-asset engine/a.png engine/b.png", "migration-skill-before-moving")):
            self.assertIn(rule, self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)

    def test_verify_instruction_to_agent_needs_preflight_skill(self):
        """다른 에이전트에게 검증 · 재실행을 시키기 전에 preflight 스킬을 불러야 한다. 검증과 무관한 글은 둔다."""
        self.read_docs("Integration")
        self.assertIn("preflight-before-verify-instruction", self.pre("SendMessage", {"message": "gpu-release 를 항목 전체로 다시 돌려 주세요"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(self.pre("SendMessage", {"message": "w-notes 를 w-integ 에 병합해 주세요"}))
        # 다시 돌리라는 지시가 아닌 병합 지시문: 낱말 '검증' · 'preflight' · 'lint --all' 만으로는 걸지 않는다(2026-12-19)
        for message in ("w-a 를 합치고 py -3 -m Scripts lint --all 을 통과시킨다. 검증은 검증 담당이 한다", "preflight 는 돌리지 않는다. 빌드 · cmake · ctest 를 돌리지 않는다",
                        "w-integ-ready 갱신"):
            self.assertIsNone(self.pre("SendMessage", {"message": message}), message)
        for message in ("bash Scripts/verify/preflight/preflight.sh --no-linux 로 검증", "py -3 -m Scripts preflight --from cpu", "체인 editor 를 다시 돌려 주세요",
                        "cd build/Ninja-Release && ctest -R Net 을 재실행"):
            self.assertIn("preflight-before-verify-instruction", self.find_refusal("SendMessage", {"message": message}), message)
        self.post("Skill", {"skill": "agent-dispatch"})
        self.assertIn("preflight-before-verify-instruction", self.pre("Agent", {"prompt": "작업 종류: script-run\ngpu-release 를 다시 돌려 주세요"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.post("Skill", {"skill": "preflight"})
        self.assertIsNone(self.pre("SendMessage", {"message": "gpu-release 를 --rerun-failed 로 이어 주세요"}))

    def test_last_reply_refuses_unchecked_endings(self):
        """\"있을 수 있다\" · \"확인하지 못했다\" 로 끝내는 보고는 막고, 이유를 단 확인 불가는 둔다. 영어 답 · 지어낸 말 검사도 그대로다."""
        with open(os.path.join(hook_policy.HOOK_DIR, "HookRules.json"), encoding="utf-8") as stream:
            rules = json.load(stream)["_reply"]
        find = lambda text: hook_policy.find_reply_problems(text, rules)
        self.assertTrue(find("같은 결함이 다른 곳에도 있을 수 있습니다. 나머지 파일은 확인하지 못했습니다."))
        self.assertTrue(find("정적 검사는 확인하지 못했다."))
        self.assertEqual(find("Scripts 259 개를 전수 검사했고 정의 없는 이름은 0 개입니다."), [])
        self.assertEqual(find("확인 불가 사유: 실기기가 필요하다. 다른 곳에도 있을 수 있다."), [])
        self.assertTrue(find("This is an English reply that goes on for a good while to pass the minimum letters rule."))
        self.assertTrue(find("나머지 두 곳은 같은 방식으로 규칙을 더하면 막을 수 있습니다."))
        self.assertTrue(find("규칙 29 로 합치는 쪽을 원하시면 그렇게 하겠습니다."))
        self.assertEqual(find("사용자 결정 필요: 옛 Derived 백업 폴더를 지울까요, 옮길까요?"), [])

    def test_skills_cover_rule_files_and_auth_code(self):
        """ponytail 은 규칙 문서 · 훅 편집 앞에서도, security-and-hardening 은 온라인 폴더 밖의 인증 · 통신 파일 앞에서도 요구된다(2026-12-12 사용자: 남은 빈틈을 다 막아라)."""
        for path in ("D:/P/docs/agents/CppStyle.md", "D:/P/.claude/hooks/HookRules.json", "D:/P/CLAUDE.md"):
            self.assertIn("ponytail-before-writing", self.pre("Edit", {"file_path": path})["hookSpecificOutput"]["permissionDecisionReason"], path)
        self.post("Skill", {"skill": "ponytail"})
        self.read_docs("CppStyle", "NamingCpp", "Testing")
        for path in ("D:/P/Source/Engine/Net/Network/NetConnection.cpp", "D:/P/Source/Foundation/Network/Http/HttpClient.cpp", "D:/P/Source/Engine/Gameplay/UserSettings/LoginTokenStore.cpp",
                     "D:/P/Scripts/online/receipt_check.py", "D:/P/Test/Unit/Engine/Diagnostics/Telemetry/TestCrashUploadAuth.cpp",
                     # 온라인 서버 · 로그인 · 영수증 · 속도 제한 · 서버 설정(Test/Unit 거울 포함)
                     "D:/P/Source/Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.cpp", "D:/P/Config/Server/Online/Providers/Hub.receipts.json",
                     "D:/P/Test/Unit/Game/Framework/Runtime/Online/RateLimit/Server/TestRateLimiter.cpp", "D:/P/Source/Engine/System/Config/NetSendThrottleSettings.h",
                     "D:/P/Test/Unit/Engine/Net/Server/TestOpsHTTPEndpoint.cpp", "D:/P/Source/Game/Samples/Hub/Online/Server/HubOnlineServer.cpp",
                     "D:/P/Source/Game/Framework/Kits/Feature/Storage/SQLStore/Server/PostgresConnection.cpp"):
            self.assertIn("security-before-online-server", self.find_refusal("Edit", {"file_path": path}), path)
        # 낱말 머리가 아닌 글자 조각(catalogInheritance 의 login, Possession 의 session, Authored)은 걸지 않는다
        self.read_docs("EditorUI", "Rendering")
        for path in ("D:/P/Source/Editor/Panels/Catalog/Model/CatalogInheritanceView.cpp", "D:/P/Source/Game/Framework/Runtime/Character/Control/AutoPlayPossession.cpp",
                     "D:/P/Test/Unit/Engine/World/Environment/Fog/TestAuthoredColorBoundary.cpp", "D:/P/Source/Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.cpp",
                     "D:/P/Source/Core/String/MarkupToken.h", "D:/P/Source/Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"):
            self.assertIsNone(self.pre("Edit", {"file_path": path}), path)
        self.post("Skill", {"skill": "security-and-hardening"})
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/Source/Engine/Net/Network/NetConnection.cpp"}))

    def test_merge_doc_is_forced_and_debug_skill_is_not_asked_per_edit(self):
        """검증 · push · 병합 · 작업자 띄우기는 Integration.md 를 읽은 뒤에만 된다(2026-12-12 사용자 지적: 문서 · 스킬 누락). 읽기만 하는 종류는 묻지 않는다.
        코드 · 설정 편집 앞에는 scenario-debug(10KB)를 요구하지 않는다. 일반 결함 차례는 편집 앞에 이미 요구되는 ponytail 에 있다(2026-12-19)."""
        self.post("Skill", {"skill": "preflight"})
        self.post("Skill", {"skill": "ponytail"})
        self.read_docs("NamingCpp")
        for command in ("git push origin abc:main", "git worktree add -b w-x D:/LT-wt/x main", "bash Scripts/verify/preflight/preflight.sh --no-linux > p.log 2>&1"):
            self.assertIn("doc-integration-before-integrating", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        self.assertIn("doc-integration-before-agent", self.pre("SendMessage", {"message": "w-notes 를 병합해 주세요"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.post("Skill", {"skill": "agent-dispatch"})
        for kind in ("find", "web", "survey"):
            self.assertNotIn("doc-integration-before-agent", self.find_refusal("Agent", {"prompt": f"작업 종류: {kind}\nX 를 찾는다"}), kind)
        self.assertIn("doc-integration-before-agent", self.find_refusal("Agent", {"prompt": "작업 종류: implement\n범위 A. 완료 조건 B"}))
        self.assertIsNone(self.pre("Edit", {"file_path": "D:/P/Scripts/verify/preflight/preflight_run.py"}))
        self.read_docs("Integration")
        self.assertIsNone(self.pre("SendMessage", {"message": "w-notes 를 병합해 주세요"}))
        self.assertIsNone(self.pre("Bash", {"command": "git worktree add -b w-x D:/LT-wt/x main"}))

    def test_pipe_after_preflight_is_refused(self):
        """파이프로 띄운 preflight 는 작업을 멈춰도 본체 · App.exe 가 남는다 — 스킬을 불렀어도 거절하고, 리다이렉트는 둔다."""
        self.post("Skill", {"skill": "preflight"})
        self.read_docs("Integration")
        for command in ("bash Scripts/verify/preflight/preflight.sh --no-linux | tail -40", "bash Scripts/verify/preflight/preflight.sh --no-linux 2>&1 | tee build/p.log",
                        "cd D:/P && bash Scripts/verify/preflight/preflight.sh --dry-run |& tail", "bash Scripts/verify/preflight/preflight.sh --dry-run 2>&1|grep OK"):
            self.assertIn("no-piped-preflight", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        for command in ("bash Scripts/verify/preflight/preflight.sh --no-linux > build/p.log 2>&1", "bash Scripts/verify/preflight/preflight.sh --dry-run &> build/p.log",
                        "bash Scripts/verify/preflight/preflight.sh --dry-run || echo failed", "git show HEAD:Scripts/verify/preflight/preflight.sh | head -3",
                        "bash Scripts/verify/preflight/preflight.sh --dry-run > a.log 2>&1; tail -3 a.log | grep OK"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_shell_background_preflight_is_refused(self):
        """셸 `&` 로 띄운 preflight 는 셸이 먼저 끝나 완료 알림이 오지 않고 본체가 고아로 남는다. 거절하고, `&&` · `2>&1` · `>&` · `&>` 는 둔다."""
        self.post("Skill", {"skill": "preflight"})
        self.read_docs("Integration")
        for command in ("bash Scripts/verify/preflight/preflight.sh --no-linux > build/p.log 2>&1 &", "bash Scripts/verify/preflight/preflight.sh --no-linux &",
                        "(cd D:/P && bash Scripts/verify/preflight/preflight.sh --no-linux > p.log 2>&1) &", "bash Scripts/verify/preflight/preflight.sh >&p.log & echo started",
                        "cd D:/P && bash Scripts/verify/preflight/preflight.sh --dry-run >& p.log &",
                        "py -3 -m Scripts preflight --no-linux | tail -3"):
            self.assertIn("no-piped-preflight", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        for command in ("bash Scripts/verify/preflight/preflight.sh --dry-run && echo ok", "cd D:/P && bash Scripts/verify/preflight/preflight.sh --no-linux > p.log 2>&1",
                        "bash Scripts/verify/preflight/preflight.sh --dry-run >& p.log", "bash Scripts/verify/preflight/preflight.sh --dry-run >&2",
                        "bash Scripts/verify/preflight/preflight.sh --dry-run &> p.log && tail -3 p.log"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_shell_code_exploration_is_refused(self):
        """셸로 파일을 읽거나 찾는 명령은 거절하고, 실행 결과를 거르는 파이프 · Git 하위 명령 · 코드 인텔리전스 CLI 는 둔다(사용자 결정 2026-11-27)."""
        for tool, command in (("Bash", "grep -rn foo Source"), ("Bash", "cd x && cat a.h"), ("Bash", "git grep -n foo"), ("Bash", "git -C D:/P grep foo"),
                              ("Bash", "sed -i 's/a/b/' Source/A.h"), ("Bash", "ls; find . -name '*.h'"), ("Bash", "ls | xargs grep foo"),
                              ("Bash", "cat > msg.txt <<'EOF'\nx\nEOF"), ("PowerShell", "Select-String -Path a.h -Pattern x"), ("Monitor", "awk '{print}' a.log"),
                              ("PowerShell", "Get-Content Source/A.h | Select-String x"), ("PowerShell", "$t = Get-Content a.h; $t"), ("PowerShell", "ls; Get-Content a.h"),
                              ("PowerShell", "Get-ChildItem *.h | ForEach-Object { Get-Content $_ }"), ("PowerShell", "(Get-Content a.h).Count"),
                              # 파이프 뒤라도 파일을 읽는 꼴: 목록을 받은 Get-Content · Select-String, -Path 를 준 Select-String
                              ("PowerShell", "ls Source/*.h | Get-Content"), ("PowerShell", "Get-ChildItem Source -Filter *.h | Get-Content"),
                              ("PowerShell", "Get-ChildItem -Recurse Source -Filter *.h | Select-String Foo"), ("PowerShell", "gci Source | Select-String Foo"),
                              ("PowerShell", "py x | Select-String -Path Source/A.h -Pattern y"), ("PowerShell", "py x | Select-String -LiteralPath a.h y")):
            self.assertIn("no-shell-code-exploration", self.pre(tool, {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        self.post("Skill", {"skill": "preflight"})
        for command in ("ctest -R foo | grep Passed", "git log --grep stash", "git cat-file -p HEAD", "git gc", "codegraph query Foo",
                        "cmake --build --preset Ninja-Release 2>&1 | tail -3 | sed -n 1p"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)
        # 실행 결과를 PowerShell 로 거르는 것은 `| grep` 과 같다(2026-12-19)
        for command in ("py -3 -m Scripts lint 2>&1 | Select-String 'error'", "git log --oneline | Select-String fix | Select-Object -First 5",
                        "Get-Process | Where-Object { $_.Name -match 'App' }", "py -3 tool.py | Out-String | Select-String -Pattern x",
                        "git ls-files | Select-String x", "git log | Select-String x", "git ls-files Source | Select-String -Pattern 'Foo'"):
            self.assertIsNone(self.pre("PowerShell", {"command": command}), command)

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
        self.post("Skill", {"skill": "preflight"})
        for command in ("cmake --build --preset Ninja-Debug", "git -C .claude/worktrees/x log", "cd build/Ninja-Debug && ctest -R foo"):
            self.assertIsNone(self.pre("Bash", {"command": command}))

    def test_worker_writes_stay_out_of_the_main_tree(self):
        main_file = {"file_path": os.path.join(hook_policy.PROJECT_ROOT, "README.md")}
        other_file = {"file_path": "C:/Users/u/AppData/Local/Temp/claude/x/scratchpad/a.txt"}

        def call(extra, tool_input):
            return hook_policy.ToolPolicy({"hook_event_name": "PreToolUse", "session_id": "t", "tool_name": "Write", "tool_input": tool_input, **extra}).on_pre_tool_use()

        worker = {"agent_id": "a1", "agent_type": "general-purpose"}
        self.assertIn("no-subagent-write-in-main-tree", call(worker, main_file)["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(call(worker, other_file))
        self.assertIsNone(call({"agent_id": "a2", "agent_type": "integrator"}, main_file))
        self.assertIsNone(call({}, main_file))

    def test_python_from_standard_input_is_refused(self):
        for command in ("py -3 - <<'EOF'", "python - < a.py", "echo x | py -3 -", "cd x && py -3 -I - a b", "py -3 <<EOF"):
            self.assertIn("no-python-from-stdin", self.pre("Bash", {"command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
        for command in ("py -3 -X utf8 - <<'EOF'", "cd x && PYTHONUTF8=1 py -3 - <<'EOF'\nimport re\nEOF"):   # 값을 띄어 받는 옵션(-X · -W)과 앞에 둔 환경 변수 대입
            self.assertIn("no-python-from-stdin", self.find_refusal("Bash", {"command": command}), command)
        for command in ("py -3 -m Scripts lint", "py -3 .claude/hooks/test_tool_policy.py", "py -3 -c \"print(1)\"", "py -3 -I a.py -", "py -3 -X utf8 a.py -"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)

    def test_any_of_requirement(self):
        target = {"file_path": "D:/P/Source/Engine/Rendering/Graphics/RHI/Vulkan/V.cpp"}
        self.read_docs("CppStyle", "Rendering")
        self.post("Skill", {"skill": "ponytail"})
        self.assertIsNotNone(self.pre("Edit", target))
        self.post("mcp__plugin_context7_context7__query-docs", {})
        self.assertIsNotNone(self.pre("Edit", target))
        self.post("Skill", {"skill": "source-driven-development"})
        self.assertIsNone(self.pre("Edit", target))

    def test_forbidden_commands_and_generated_files(self):
        marked_json = os.path.join(hook_policy.STATE_DIR, "Table.generated.json")
        Path(marked_json).write_text('{"_generated": "x"}', encoding="utf-8")
        refused = {
            "no-git-stash": [("Bash", {"command": "git stash"}), ("Bash", {"command": "cd x && git -C D:/P stash pop"}), ("PowerShell", {"command": "git stash push -m a"})],
            "move-with-tools": [("Bash", {"command": "git mv Source/Engine/A.h Source/Engine/B/A.h"}), ("Bash", {"command": "git mv Content/game/a.png Content/game/b.png"})],
            "no-hand-edit-generated": [("Edit", {"file_path": "D:/P/Content/game/testbed/materials/matgraph/layered_stone.gen.material"}),
                                       ("Write", {"file_path": "D:/P/Content/shaders/matgraph/x_1a2b.hlsl"})],
            "no-hand-edit-generated-json": [("Edit", {"file_path": marked_json})],
            "no-hand-edit-lint-baseline": [("Edit", {"file_path": "D:/P/Scripts/lint/rules/magic_literals/MagicLiteralsBaseline.json"}),
                                           ("Write", {"file_path": "D:/P/Scripts/lint/rules/naming_words/NamingWordsBaseline.json"})],
            "no-banned-header-name": [("Write", {"file_path": "D:/P/Source/Engine/Audio/AudioTypes.h"}), ("Write", {"file_path": "D:/P/Source/Engine/X/LiveReloadWatch.h"})],
            "no-per-folder-constants-header": [("Write", {"file_path": "D:/P/Source/Engine/Audio/AudioConstants.h"})],
        }
        self.post("Skill", {"skill": "ponytail"})
        self.read_docs("CppStyle", "FolderLayout", "Rendering", "NamingCpp")
        for name, calls in refused.items():
            for tool, tool_input in calls:
                self.assertIn(name, self.pre(tool, tool_input)["hookSpecificOutput"]["permissionDecisionReason"], (tool, tool_input))
        self.post("Skill", {"skill": "security-and-hardening"})   # 온라인 키트 경로의 다른 규칙을 채운다
        for tool, tool_input in (("Bash", {"command": "git log --grep stash"}), ("Bash", {"command": "git mv docs/a.md docs/b.md"}),
                                 ("Edit", {"file_path": "D:/P/Content/game/testbed/materials/matgraph/layered_stone.matgraph.xml"}),
                                 ("Edit", {"file_path": "D:/P/Config/Dev/AssetReferenceFields.json"}),
                                 ("Edit", {"file_path": "D:/P/Config/Dev/Hand.generated.json"}),   # 생성물인지는 이름이 아니라 `_generated` 칸이 정한다
                                 ("Edit", {"file_path": os.path.join(hook_policy.PROJECT_ROOT, "Config/Dev/AssetReferenceFields.json")}),
                                 ("Write", {"file_path": "D:/P/Source/Core/Base/Constants.h"}),
                                 ("Edit", {"file_path": "D:/P/Source/Engine/Audio/AudioConstants.h"}),
                                 ("Write", {"file_path": "D:/P/Source/Engine/Audio/TypeRegistry.h"}), ("Write", {"file_path": "D:/P/Source/Engine/X/LiveOpsReload.h"}),
                                 ("Write", {"file_path": "D:/P/Source/Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h"}),
                                 ("Write", {"file_path": os.path.join(hook_policy.PROJECT_ROOT, "Source/Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h")}),  # 있는 파일은 다시 써도 된다. 경로는 move-source 가 고치게 한 글로 적는다
                                 ("Edit", {"file_path": "D:/P/Source/Engine/Audio/AudioTypes.h"})):
            self.assertIsNone(self.pre(tool, tool_input), (tool, tool_input))

    def test_rule_documents_are_required_by_path(self):
        """경로로 정해지는 규칙 문서(AGENTS.md 표)는 그 경로를 고치기 전에 Read 해야 한다. 절만 읽어도 되고, 자동 요약 뒤에는 다시 읽는다(사용자 2026-12-12)."""
        self.post("Skill", {"skill": "ponytail"})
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
        hook_policy.ToolPolicy({"hook_event_name": "PreCompact", "session_id": "t"}).clear_skill_markers()
        self.post("Skill", {"skill": "ponytail"})
        self.assertIn("doc-cppstyle-before-cpp", self.pre("Edit", {"file_path": "D:/P/Source/Core/A.h"})["hookSpecificOutput"]["permissionDecisionReason"])

    def test_new_cpp_type_declaration_needs_naming_document(self):
        """새 class · struct · enum · using 을 들이는 C++ 편집만 NamingCpp 를 요구한다. 앞 선언 · 있던 형식의 몸통 고침은 아니다."""
        self.post("Skill", {"skill": "ponytail"})
        self.read_docs("CppStyle", "FolderLayout")
        path = "D:/P/Source/Core/A.h"
        declaring = ("class SW_API LoadHandle\n{", "    struct Entry : Base\n", "enum class Mode : uint8\n{", "using DrawFunction = void (*)();",
                     "template <typename T> class Pool final\n", "namespace { struct Local { int _a; }; }",
                     "template <typename T> using Handle = Slot<T>;")
        for text in declaring:
            self.assertIn("doc-naming-before-new-type", self.find_refusal("Edit", {"file_path": path, "old_string": "x", "new_string": text}), text)
        self.assertIn("doc-naming-before-new-type", self.find_refusal("Write", {"file_path": path, "content": "struct Fresh\n{\n};\n"}))
        for old, new in (("x", "class IRHIDevice;\nstruct tm value{};\nfriend class Other;\nusing namespace sw;\nusing Base::draw;"),
                         ("class Kept\n{\n int _a;", "class Kept\n{\n int _b;"), ("int a;", "int b;")):
            self.assertIsNone(self.pre("Edit", {"file_path": path, "old_string": old, "new_string": new}), new)
        self.read_docs("NamingCpp")
        self.assertIsNone(self.pre("Edit", {"file_path": path, "old_string": "x", "new_string": declaring[0]}))

    def test_debugger_escape_is_refused(self):
        """MCP 디버거(mcp-windbg)의 명령은 셸 훅을 비켜 간다. 외부 실행 · 붙기 · 확장 · 스크립트 읽기 · 파일 쓰기는 대소문자 · `;` 뒤 이어 쓰기까지 거절한다."""
        for tool in ("mcp__mcp-windbg__run_cdb_command", "mcp__mcp-windbg__run_kd_command"):
            for command in (".shell dir", "kb; .SHELL -ci \"k\" calc", "!!dir", ".create notepad.exe", ".attach 0n1234", ".load C:/x.dll", ".loadby sos clr",
                            ".scriptload a.js", ".scriptrun a.js", ".writemem C:/a.bin 0 L10", ".dump /ma C:/a.dmp", ".logopen C:/a.log", "$<C:/a.txt",
                            "$$>a<C:/a.txt arg", "$$><C:/a.txt", "j 1 '.shell dir'; kb"):
                self.assertIn("no-debugger-escape", self.pre(tool, {"session_id": "s", "command": command})["hookSpecificOutput"]["permissionDecisionReason"], command)
            for command in ("~*k", "!analyze -v", "!locks", "kb", "lm", ".reload /f", "dt sw!Foo", ".frame 3", ".ecxr"):
                self.assertIsNone(self.pre(tool, {"session_id": "s", "command": command}), command)

    def test_manual_scenario_run_is_refused_by_its_words(self):
        """손으로 돌리는 시나리오는 App 실행의 인자로 판정한다. 글을 쪼개거나 변수 · 배열 · 안쪽 셸에 담아도 걸리고, 다른 명령의 인자에 적힌 글은 걸리지 않는다."""
        rule = "scenario-debug-before-manual-scenario"
        for tool, command in (("Bash", "build/Ninja-Debug/Bin/App.exe -EnableEditor -scenario=a.scenario.xml -unattended"),
                              ("Bash", "cd build/Ninja-Debug/Bin && ./App --scenario=a,b"), ("Bash", "./app.exe scenario=a"),
                              ("Bash", "./App.exe \"-scen\"\"ario=a\""), ("Bash", "./App.exe '-scen''ario=a'"), ("Bash", "./App.exe -scen\\ario=a"), ("Bash", "./App.exe $'-scenario=a'"),
                              ("Bash", "S=-scenario=a; ./App.exe -unattended $S"), ("Bash", "export ARG=\"-scenario=a\"\ntimeout 60 ./App.exe ${ARG}"),
                              ("Bash", "ARGS=(-EnableEditor -scenario=a); ./App.exe \"${ARGS[@]}\""), ("Bash", "EXE=./Ap; K=scenario; ${EXE}p.exe -$K=a"),
                              ("Bash", "CMD=\"./App.exe -scenario=a\"; $CMD"), ("Bash", "for s in -scenario=a; do ./App.exe $s; done"),
                              ("Bash", "bash -c './App.exe -scenario=a'"), ("Bash", "wsl -e bash -lc \"cd ~/x && xvfb-run Bin/App -vk -scenario=a\""),
                              ("PowerShell", "& .\\build\\Bin\\App.exe -EnableEditor -scenario=a"), ("PowerShell", "$s = '-scen' + 'ario=a'; & .\\App.exe $s"),
                              ("PowerShell", "$list = @('-unattended', '-scenario=a'); .\\App.exe @list"),
                              ("PowerShell", "Start-Process -FilePath .\\App.exe -ArgumentList '-unattended','-scenario=a' -Wait"),
                              ("PowerShell", "cmd /c \"build\\Bin\\App.exe -scenario=a\"")):
            self.assertIn(rule, self.find_refusal(tool, {"command": command}), command)
        for command in ("git log --oneline --grep \"App.exe -scenario=\"", "echo 'App -scenario=a.scenario.xml 로 돌린다'", "timeout 60 ./App.exe -unattended",
                        "./App.exe -scenario-backends=dx12 -test-filter=a", "ls build/Ninja-Debug/Bin/App.exe; py -3 tool.py -scenario=a", "./WebApp.exe -scenario=a",
                        "S=-scenario=a; echo $S"):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)
        self.post("Skill", {"skill": "scenario-debug"})
        self.assertIsNone(self.pre("Bash", {"command": "S=-scenario=a; ./App.exe $S"}))

    def test_split_or_indented_commands_reach_the_rules(self):
        """명령 글의 정규식은 낱말로 풀어 다시 적은 글에도 건다. 따옴표로 쪼갠 낱말, 변수에 담은 명령, 앞 공백 · 예약어 뒤의 명령이 지나가지 않는다."""
        for command, rule in (("git st\"\"ash", "no-git-stash"), ("G=git; $G stash pop", "no-git-stash"), (" git stash", "no-git-stash"),
                              ("if true; then git stash; fi", "no-git-stash"), ("cd x\n  git push origin a:main", "preflight-before-push"),
                              ("for b in a b; do git push origin $b; done", "preflight-before-push"), ("GIT_LFS_SKIP_SMUDGE=1 git push origin a:main", "preflight-before-push"),
                              ("cd build/Ninja-Release && time ctest -L import", "preflight-before-push"),
                              ("py -3 -m Scripts 'scenario-bis'ect editor", "scenario-debug-before-manual-scenario"), ("c\"\"at a.h", "no-shell-code-exploration")):
            self.assertIn(rule, self.find_refusal("Bash", {"command": command}), command)
        for command in ("git log --grep 'git stash'", "git commit-tree abc", "echo x | cat > /dev/null", "git show HEAD:Scripts/verify/preflight/preflight.sh | head -3",
                        "py -3 tool.py --note \"then git stash\" 2>&1 | tail -3", "NOTE='git stash 는 쓰지 않는다'; py -3 tool.py --note \"$NOTE\""):
            self.assertIsNone(self.pre("Bash", {"command": command}), command)
        # 변수의 값(자료)은 명령 줄에 풀어 적지 않는다: 값에 든 낱말이 한 줄에서 낱말을 찾는 규칙(one-build-in-main-tree)에 걸리면 안 된다.
        self.assertIsNone(self.pre("PowerShell", {"command": "$names = 'ctest|cmake|ninja'\nGet-Process | Where-Object { $_.Name -match $names -and $_.Path -like '*LT-wt*' }"}))

    def test_marker_command_skips_the_rules_only_for_itself(self):
        """표지를 남기는 명령(codegraph CLI)은 그 단순 명령만 셸 규칙에서 빠진다. 같은 줄의 다른 명령은 걸리고, 인자에 적힌 `codegraph query` 는 표지를 남기지 않는다."""
        self.assertIsNone(self.pre("Bash", {"command": "cd D:/P && codegraph query \"find grep callers\" | head -20"}))
        self.assertIsNone(self.pre("Bash", {"command": "for s in A B; do echo \"== $s\"; codegraph callers \"$s\" 2>&1 | sed -n '3,30p'; done"}))   # 뺀 명령 뒤의 `|` 는 제자리에 남는다
        self.assertIn("no-git-stash", self.pre("Bash", {"command": "codegraph query Foo; git stash"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIn("no-shell-code-exploration", self.pre("Bash", {"command": "codegraph query Foo && grep -rn Foo Source"})["hookSpecificOutput"]["permissionDecisionReason"])
        self.post("Bash", {"command": "git log --grep \"codegraph query\""})
        self.assertIsNotNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}))   # 인자에 적힌 글은 표지를 남기지 않는다
        self.post("Bash", {"command": "cd D:/P && codegraph callers Foo | head -5"})
        self.assertIsNone(self.pre("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}))

    def test_plugin_agents_without_graph_tools_can_read_source(self):
        """feature-dev 에이전트는 CodeGraph · Skill 도구가 없어 표지를 남길 수 없다 — 읽기 규칙에서 빼고, 다른 에이전트는 그대로 막는다."""
        def pre(agent_type, tool, tool_input):
            return hook_policy.ToolPolicy({"hook_event_name": "PreToolUse", "session_id": "t", "agent_id": "a", "agent_type": agent_type,
                                           "tool_name": tool, "tool_input": tool_input}).on_pre_tool_use()

        for agent_type in ("feature-dev:code-explorer", "feature-dev:code-architect", "feature-dev:code-reviewer"):
            for tool, tool_input in (("Read", {"file_path": "D:/P/Source/Engine/A.h"}), ("Grep", {"pattern": "x", "path": "D:/P/Source/Core"}),
                                     ("Glob", {"pattern": "**/*.cpp", "path": "D:/P/Source/Game"})):
                self.assertIsNone(pre(agent_type, tool, tool_input), (agent_type, tool))
        self.assertIsNotNone(pre("general-purpose", "Read", {"file_path": "D:/P/Source/Engine/A.h"}))

    def test_rules_without_other_cases_refuse_their_paths(self):
        """거절 사례가 없던 규칙(perf · platform · rendering)도 제 경로 · 명령에서 건다. 커밋 메시지는 파일로 넘기므로 성능 규칙에 걸리지 않는다."""
        self.post("Skill", {"skill": "ponytail"})
        self.post("Skill", {"skill": "source-driven-development"})
        self.read_docs("CppStyle")
        self.assertIn("doc-platform-before-platform", self.find_refusal("Edit", {"file_path": "D:/P/Source/Engine/Platform/Input/Android/AndroidInput.cpp"}))
        self.assertIn("doc-rendering-before-render", self.find_refusal("Edit", {"file_path": "D:/P/Source/Engine/Rendering/Renderer/Pipeline/Pass.cpp"}))
        for command in ("build/Ninja-Release/Bin/App.exe -gv_profileFrames=300", "ctest -R Benchmark"):
            self.assertIn("perf-skill-before-perf-work", self.find_refusal("Bash", {"command": command}), command)
        self.assertNotIn("perf-skill-before-perf-work", self.find_refusal("Bash", {"command": "git commit -q -F msg.txt"}))


class LocalOverrideTest(unittest.TestCase):
    """git 밖 덮어쓰기 파일(LOCAL_RULES_PATH)은 금지가 아닌 규칙 하나만 끈다. 꼴이 틀리면 모든 도구 호출을 거절로 닫는다(파일 하나로 훅 전체가 꺼지지 않게)."""

    def setUp(self):
        folder = tempfile.mkdtemp()
        self.saved = (hook_policy.STATE_DIR, hook_policy.LOCAL_RULES_PATH)
        hook_policy.STATE_DIR = os.path.join(folder, "state")   # 사례마다 새 규칙 캐시. 앞 사례의 캐시가 덮어쓰기 파일 없음으로 판정해 둔 것을 쓰지 않게
        hook_policy.LOCAL_RULES_PATH = os.path.join(folder, "HookRules.local.json")

    def tearDown(self):
        hook_policy.STATE_DIR, hook_policy.LOCAL_RULES_PATH = self.saved

    def write_override(self, data: bytes):
        Path(hook_policy.LOCAL_RULES_PATH).write_bytes(data)

    def run_main(self, payload: dict):
        """진입점을 이 프로세스에서 돌린다(패치한 경로가 subprocess 로는 넘어가지 않는다). (종료 코드, 낸 JSON 이나 None)."""
        import io
        saved = (sys.stdin, sys.stdout, sys.stderr)
        sys.stdin = io.TextIOWrapper(io.BytesIO(json.dumps({"session_id": "local", **payload}).encode()))
        sys.stdout, sys.stderr = io.TextIOWrapper(io.BytesIO()), io.StringIO()
        try:
            code = hook_policy.main()
            written = sys.stdout.buffer.getvalue()
        finally:
            sys.stdin, sys.stdout, sys.stderr = saved
        return code, (json.loads(written) if written else None)

    def test_named_rule_is_the_only_one_skipped(self):
        before = [rule["name"] for rule in hook_policy.RuleTable.build_cache()["table"]["_rules"]]
        self.write_override('\ufeff{"disableRule": "ponytail-before-writing"}'.encode())   # PowerShell 이 붙이는 BOM 도 읽는다
        table = hook_policy.RuleTable.build_cache()["table"]
        self.assertEqual([name for name in before if name != "ponytail-before-writing"], [rule["name"] for rule in table["_rules"]])
        self.assertIsNone(self.run_main({"hook_event_name": "PreToolUse", "tool_name": "Edit", "tool_input": {"file_path": "D:/P/docs/NEXT.md"}})[1])
        context = self.run_main({"hook_event_name": "SubagentStart", "agent_id": "a", "agent_type": "scout"})[1]["hookSpecificOutput"]["additionalContext"]
        self.assertIn("규칙 ponytail-before-writing 을 껐다", context)

    def test_broken_override_refuses_every_tool_call(self):
        cases = {b"{ broken": "읽지 못한다", b"": "읽지 못한다", b'{"disableRules": ["ponytail-before-writing"]}': "꼴은", b'{"disableRule": ["a", "b"]}': "꼴은",
                 b'{"disableRule": "no-such-rule"}': "HookRules.json 에 없다", b'{"disableRule": "no-git-stash"}': "금지(never)",
                 b'{"disableRule": "no-agent-write-local-rules"}': "금지(never)", b"\xff\xfe{}": "읽지 못한다"}
        for data, words in cases.items():
            self.write_override(data)
            code, output = self.run_main({"hook_event_name": "PreToolUse", "tool_name": "Read", "tool_input": {"file_path": "D:/P/docs/NEXT.md"}})
            self.assertEqual((code, output["hookSpecificOutput"]["permissionDecision"]), (0, "deny"), data)
            for expected in (words, hook_policy.LOCAL_RULES_PATH):   # 어느 파일이 왜 깨졌는지 거절 글에 있다
                self.assertIn(expected, output["hookSpecificOutput"]["permissionDecisionReason"], data)
        os.remove(hook_policy.LOCAL_RULES_PATH)   # 고치거나 지우면 바로 풀린다(깨진 표는 캐시에 남지 않는다)
        self.assertEqual(self.run_main({"hook_event_name": "PreToolUse", "tool_name": "Read", "tool_input": {"file_path": "D:/P/docs/NEXT.md"}}), (0, None))

    def test_agents_cannot_write_the_override_file(self):
        def refusal(tool, tool_input):
            decision = hook_policy.ToolPolicy({"hook_event_name": "PreToolUse", "session_id": "t", "tool_name": tool, "tool_input": tool_input}).on_pre_tool_use()
            return decision["hookSpecificOutput"]["permissionDecisionReason"] if decision else ""

        for tool, tool_input in (("Skill", {"skill": "ponytail"}), ("Read", {"file_path": "D:/P/docs/agents/FolderLayout.md"})):   # 앞선 규칙(글 쓰기 · 새 파일)을 채운다
            hook_policy.ToolPolicy({"hook_event_name": "PostToolUse", "session_id": "t", "tool_name": tool, "tool_input": tool_input}).on_post_tool_use()
        for tool, tool_input in (("Write", {"file_path": "D:\\P\\.claude\\hooks\\HookRules.local.json"}), ("Edit", {"file_path": "D:/P/.claude/hooks/hookrules.local.json"}),
                                 ("Bash", {"command": "echo '{}' > .claude/hooks/HookRules.local.json"}), ("Bash", {"command": "cp a.json .claude/hooks/HookRules.lo''cal.json"}),
                                 ("PowerShell", {"command": "'{}' | Out-File .claude\\hooks\\HookRules.local.json"}),
                                 ("PowerShell", {"command": "Set-Content -Path .claude/hooks/HookRules.local.json -Value '{}'"})):
            self.assertIn("no-agent-write-local-rules", refusal(tool, tool_input), (tool, tool_input))
        self.assertNotIn("no-agent-write-local-rules", refusal("Write", {"file_path": "D:/P/.claude/hooks/HookRules.json"}))


class RuleTableHeadTest(unittest.TestCase):
    """훅 규칙 표도 저장소 표와 같은 머리(`_comment` + `_` 접두 camelCase 칸 키)다. 훅은 표준 라이브러리만 쓰므로 머리 확인은 이 테스트가 한다."""

    def test_hook_tables_have_the_table_head(self):
        require_table(Path(__file__).with_name("HookRules.json"))

    def test_rules_point_at_existing_skills_and_scripts(self):
        """없는 스킬 · 스크립트를 가리키는 규칙은 영영 안 걸리거나(스크립트) 영영 못 푼다(스킬)."""
        root = get_project_root()
        rules = json.loads(Path(__file__).with_name("HookRules.json").read_text(encoding="utf-8"))["_rules"]
        for rule in rules:
            for marker in rule["requiresAny"]:
                if marker.startswith("skill:"):
                    self.assertTrue((root / ".claude" / "skills" / marker[len("skill:"):] / "SKILL.md").is_file(), (rule["name"], marker))
            for stem, extension in re.findall(r"(\w+)\\\.(sh|py)\b", rule.get("shell", "")):
                self.assertTrue(any((root / "Scripts").rglob(f"{stem}.{extension}")), (rule["name"], f"{stem}.{extension}"))

    def test_required_documents_are_in_the_agents_index(self):
        """규칙이 요구하는 문서(doc:<이름>)는 docs/agents 에 있고 AGENTS.md 표가 가리킨다 — 둘이 어긋나면 훅이 없는 문서를 요구하거나 표가 강제를 모른다."""
        root = get_project_root()
        rules = json.loads(Path(__file__).with_name("HookRules.json").read_text(encoding="utf-8"))["_rules"]
        index = (root / "AGENTS.md").read_text(encoding="utf-8")
        names = {marker[len("doc:"):] for rule in rules for marker in rule["requiresAny"] if marker.startswith("doc:")}
        self.assertTrue(names)
        for name in names:
            self.assertTrue((root / "docs" / "agents" / f"{name}.md").is_file(), name)
            self.assertIn(f"(docs/agents/{name}.md)", index, name)


class AgentDispatchTest(unittest.TestCase):
    """validate_agent_prompt: 작업 종류 표에 맞는 종류 · 모델 · effort 만 받는다."""

    def setUp(self):
        with open(hook_policy.RULES_PATH, encoding="utf-8") as file:
            table = json.load(file)
        self.rules = table["_agentPrompt"]
        self.start = table["_subagentStart"]
        editor_types = tuple(self.start["editors"]["agentTypes"])
        self.check = lambda call, rules: hook_policy.validate_agent_prompt(call, rules, editor_types)

    def test_read_only_kind_needs_only_matching_choice(self):
        call = {"subagent_type": "scout", "model": "haiku", "effort": "low", "prompt": "작업 종류: find\nX 를 찾는다"}
        self.assertIsNone(self.check(call, self.rules))
        self.assertIn("model", self.check({**call, "model": "opus"}, self.rules))
        self.assertIn("effort", self.check({**call, "effort": None}, self.rules))

    def test_missing_or_unknown_kind_is_refused(self):
        self.assertIn("작업 종류", self.check({"subagent_type": "scout", "prompt": "찾는다"}, self.rules))
        self.assertIn("작업 종류", self.check({"prompt": "작업 종류: whatever"}, self.rules))

    def test_editing_kind_needs_scope_and_done_condition(self):
        call = {"subagent_type": "implementer", "model": "opus", "effort": "high", "prompt": "작업 종류: implement\n고친다"}
        self.assertIn("완료 조건", self.check(call, self.rules))
        self.assertIsNone(self.check({**call, "prompt": call["prompt"] + " 대상 파일 A.cpp. 완료 조건: 테스트 통과."}, self.rules))

    def test_editing_kind_refuses_agents_without_the_worker_rules(self):
        """작업 규칙(C++17 · 빌드 금지 …)은 주입 글에만 있다 — 그 글을 받지 않는 general-purpose 로 고치는 일을 띄우면 규칙 없이 돈다."""
        call = {"subagent_type": "general-purpose", "model": "opus", "effort": "high", "prompt": "작업 종류: implement\n대상 파일 A.cpp. 완료 조건: 통과."}
        self.assertIn("implementer", self.check(call, self.rules))
        self.assertIn("implementer", self.check({**call, "subagent_type": None}, self.rules))
        loose = {**self.rules, "kinds": {**self.rules["kinds"], "implement": {**self.rules["kinds"]["implement"], "subagentTypes": ["general-purpose"]}}}
        self.assertIn("주입받는 에이전트", self.check(call, loose))   # 표를 잘못 넓혀도 훅이 거절한다

    def test_worker_rules_carry_every_required_rule(self):
        """고치는 종류는 주입 글을 받는 에이전트로만 띄우고, 그 글이 작업 규칙 정규식을 모두 담는다 — 지시문 검사에서 옮긴 강제가 약해지지 않게."""
        editors = self.start["editors"]
        text = "\n".join(self.start["context"] + editors["context"])
        for item in editors["required"]:
            self.assertTrue(any(re.search(pattern, text) for pattern in item["anyOf"]), item["name"])
        for name, kind in self.rules["kinds"].items():
            if kind["edits"]:
                self.assertLessEqual(set(kind["subagentTypes"]), set(editors["agentTypes"]), name)
        agents = Path(__file__).resolve().parents[1] / "agents"
        for name in {agent for kind in self.rules["kinds"].values() for agent in kind["subagentTypes"]} - {"general-purpose", "web-fetch", "Plan", "Explore"}:
            if ":" not in name:   # `플러그인:에이전트` 는 정의가 저장소 밖에 있다
                self.assertTrue((agents / f"{name}.md").is_file(), name)

    def test_agent_start_adds_worker_rules_by_agent_type(self):
        def start(agent_type):
            return hook_policy.ToolPolicy({"hook_event_name": "SubagentStart", "session_id": "t", "agent_id": "a", "agent_type": agent_type}).on_agent_start()["hookSpecificOutput"]["additionalContext"]

        self.assertIn("C++17", start("implementer"))
        self.assertIn("C++17", start("integrator"))
        self.assertNotIn("C++17", start("scout"))

    def test_script_run_kind_needs_its_own_text(self):
        common = "대상 파일 A.cpp. 완료 조건: 옛 이름 0."
        call = {"subagent_type": "mechanical", "model": "haiku", "effort": "low", "prompt": "작업 종류: script-run\n" + common}
        self.assertIn("돌릴 명령", self.check(call, self.rules))
        own = " 돌릴 명령 목록과 차례는 아래와 같다. 기대와 다르면 멈추고 보고한다. 손 편집 금지."
        self.assertIsNone(self.check({**call, "prompt": call["prompt"] + own}, self.rules))
        self.assertIn("model", self.check({**call, "model": "sonnet", "prompt": call["prompt"] + own}, self.rules))

    def test_single_file_fix_takes_the_middle_model(self):
        call = {"subagent_type": "implementer", "model": "sonnet", "effort": "medium", "prompt": "작업 종류: fix\n대상 파일 A.cpp. 완료 조건: 테스트 통과."}
        self.assertIsNone(self.check(call, self.rules))
        # sonnet 은 implement 에서도 증거 문구 없이 받는다(여러 층이어도 advisor 가 받친다, 사용자 2026-12-20). haiku 는 받지 않는다
        as_implement = {**call, "prompt": call["prompt"].replace("fix", "implement")}
        self.assertIsNone(self.check(as_implement, self.rules))
        self.assertIn("model", self.check({**as_implement, "model": "haiku"}, self.rules))

    def test_lower_models_need_the_required_prompt_text(self):
        """haiku · sonnet 으로 낮춘 종류는 입력이 정해진 일이라는 증거 문구를 지시문에 요구한다(사용자 2026-12-19: 성능을 지키며 haiku 를 넓힌다)."""
        fix = {"subagent_type": "implementer", "model": "haiku", "effort": "medium", "prompt": "작업 종류: fix\n대상 파일 A.cpp. 완료 조건: 테스트 통과."}
        self.assertIn("옛 글", self.check(fix, self.rules))
        spec = " 옛 글: `old` 를 새 글: `new` 로 바꾼다."
        self.assertIsNone(self.check({**fix, "prompt": fix["prompt"] + spec}, self.rules))
        survey = {"subagent_type": "surveyor", "model": "haiku", "effort": "medium", "prompt": "작업 종류: survey\n전수 조사."}
        self.assertIn("세는 명령", self.check(survey, self.rules))
        self.assertIsNone(self.check({**survey, "prompt": survey["prompt"] + " 세는 명령: rg -c X. 보고에 남은 수 / 전체 수."}, self.rules))
        self.assertIsNone(self.check({**survey, "model": "sonnet"}, self.rules))   # sonnet 은 증거 문구 없이 받는다
        review = {"subagent_type": "code-reviewer", "model": "sonnet", "effort": "medium", "prompt": "작업 종류: review\n이 변경을 본다."}
        self.assertIsNone(self.check(review, self.rules))   # 검토 기본은 sonnet medium(사용자 2026-12-20)
        self.assertIsNone(self.check({**review, "model": "opus", "effort": "high"}, self.rules))

    def test_highest_effort_needs_its_prompt_text(self):
        """기본값을 낮춘다(사용자 2026-12-20): 개편 · 계획 · 단일화도 sonnet medium 이 기본이고, xhigh 개편은 충돌을 푸는 일이라는 문구가 있어야 한다."""
        deep = {"subagent_type": "integrator", "model": "opus", "effort": "xhigh", "prompt": "작업 종류: restructure\n범위: 갈래 셋. 완료 조건: 병합 빌드 통과."}
        self.assertIn("충돌", self.check(deep, self.rules))
        self.assertIsNone(self.check({**deep, "prompt": deep["prompt"] + " 갈래 사이 충돌을 푼다."}, self.rules))
        self.assertIsNone(self.check({**deep, "effort": "high"}, self.rules))
        self.assertIsNone(self.check({**deep, "model": "sonnet", "effort": "medium"}, self.rules))
        plan = {"subagent_type": "Plan", "model": "sonnet", "effort": "medium", "prompt": "작업 종류: plan\n범위: 계획. 완료 조건: 단계 목록."}
        self.assertIsNone(self.check(plan, self.rules))
        mechanical = {"subagent_type": "mechanical", "model": "sonnet", "effort": "low", "prompt": "작업 종류: mechanical\n범위: 표 한 줄. 완료 조건: 옛 이름 0."}
        self.assertIsNone(self.check(mechanical, self.rules))

    def test_simplify_kind_is_split_from_the_conflict_kind(self):
        call = {"subagent_type": "code-simplifier:code-simplifier", "model": "opus", "effort": "medium", "prompt": "작업 종류: simplify\n범위: Source/Engine/Audio 폴더. 완료 조건: 같은 일의 사본 0."}
        self.assertIsNone(self.check(call, self.rules))
        as_restructure = {**call, "prompt": call["prompt"].replace("simplify", "restructure")}
        self.assertIn("subagent_type", self.check(as_restructure, self.rules))   # 충돌 풀기 종류에서 빠졌다
        self.assertIn("effort", self.check({**call, "effort": "xhigh"}, self.rules))

    def test_worker_tools_are_wired_and_marked(self):
        """advisor 를 두 시점에 부르라는 글은 모든 에이전트가 받는 주입 글에 있다(검토 작업자 code-reviewer 는 editors 밖이다). 그 에이전트 정의에 도구가 있고, 호출은 표지로 남는다."""
        self.assertTrue(any("advisor" in line for line in self.start["context"]))
        agents = Path(__file__).resolve().parents[1] / "agents"
        for name in ("implementer", "code-reviewer"):
            text = (agents / f"{name}.md").read_text(encoding="utf-8")
            self.assertRegex(text, r"(?m)^tools:.*\badvisor\b", name)
        with open(hook_policy.RULES_PATH, encoding="utf-8") as file:
            table = json.load(file)
        self.assertIn({"marker": "advisor", "tool": "^advisor$"}, table["_markers"])
        settings = json.loads((Path(__file__).resolve().parents[1] / "settings.json").read_text(encoding="utf-8"))
        self.assertIn("advisor", settings["hooks"]["PostToolUse"][0]["matcher"].split("|"))

    def test_fixed_output_constraint_is_refused(self):
        common = "작업 종류: implement\n대상 파일 A.cpp. 완료 조건: 테스트 통과."
        call = {"subagent_type": "implementer", "model": "opus", "effort": "high", "prompt": common}
        self.assertIsNone(self.check(call, self.rules))
        frozen = {**call, "prompt": common + " 출력 형식 · 보고 JSON 칸은 바꾸지 않는다."}
        self.assertIn("넣으면 안 되는 것", self.check(frozen, self.rules))
        allowed = {**call, "prompt": frozen["prompt"] + " 차이가 결함이면 옳은 쪽으로 맞춰 합친다."}
        self.assertIsNone(self.check(allowed, self.rules))
        self.assertIsNone(self.check({**call, "prompt": common + " 동작은 바꾸지 않는다."}, self.rules))

    def test_inherited_call_and_refused_isolation(self):
        self.assertIsNone(self.check({"subagent_type": "fork", "prompt": "이어서"}, self.rules))
        self.assertIsNotNone(self.check({"subagent_type": "fork", "isolation": "worktree", "prompt": "x"}, self.rules))


class HookEntryTest(unittest.TestCase):
    """진입점 하나가 사건마다 훅 계약의 꼴로 낸다(code.claude.com/docs/en/hooks "JSON output" · "Decision control"): 종료 코드 0 과 JSON 객체 하나, 낼 것이 없으면 빈 출력이다."""

    environment = {**os.environ, "TMPDIR": tempfile.mkdtemp()}   # 표지 · 규칙 캐시를 이 테스트만의 폴더에 둔다
    entry = os.path.join(os.path.dirname(os.path.abspath(__file__)), "hook_entry.py")

    def run_entry(self, payload):
        data = payload if isinstance(payload, bytes) else json.dumps({"session_id": "entry-test", **payload}).encode()
        return subprocess.run([sys.executable, "-I", "-S", self.entry], input=data, capture_output=True, env=self.environment)

    def read_output(self, payload):
        """종료 코드 0 으로 낸 JSON 객체입니다. 아무것도 내지 않았으면 None 입니다."""
        result = self.run_entry(payload)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        return json.loads(result.stdout.decode("utf-8")) if result.stdout else None

    def test_pre_tool_use_refuses_inside_the_hook_output(self):
        output = self.read_output({"hook_event_name": "PreToolUse", "tool_name": "Bash", "tool_input": {"command": "git stash"}})
        self.assertEqual(set(output), {"hookSpecificOutput"})
        self.assertEqual(set(output["hookSpecificOutput"]), {"hookEventName", "permissionDecision", "permissionDecisionReason"})
        self.assertEqual((output["hookSpecificOutput"]["hookEventName"], output["hookSpecificOutput"]["permissionDecision"]), ("PreToolUse", "deny"))
        self.assertIn("no-git-stash", output["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(self.read_output({"hook_event_name": "PreToolUse", "tool_name": "Bash", "tool_input": {"command": "git status"}}))

    def test_agent_call_runs_the_tool_rules_and_the_prompt_rules_together(self):
        """Agent 호출은 예전에 훅 둘(도구 정책 · 지시문 검사)이 따로 돌았다. 한 번에 둘 다 보고, 둘 다 어긋나면 사유를 함께 낸다."""
        call = {"hook_event_name": "PreToolUse", "tool_name": "Agent", "tool_input": {"subagent_type": "scout", "model": "opus", "effort": "low", "prompt": "작업 종류: find\nX 를 찾는다"}}
        reason = self.read_output(call)["hookSpecificOutput"]["permissionDecisionReason"]
        self.assertIn("agent-dispatch-before-agent", reason)
        self.assertIn("model opus", reason)
        self.assertIsNone(self.read_output({"hook_event_name": "PostToolUse", "tool_name": "Skill", "tool_input": {"skill": "agent-dispatch"}}))
        self.assertIsNone(self.read_output({"hook_event_name": "PostToolUse", "tool_name": "Read", "tool_input": {"file_path": "D:/P/docs/agents/Integration.md"}}))
        reason = self.read_output(call)["hookSpecificOutput"]["permissionDecisionReason"]
        self.assertNotIn("도구 정책", reason)
        self.assertIn("model opus", reason)
        self.assertIsNone(self.read_output({**call, "tool_input": {**call["tool_input"], "model": "haiku"}}))

    def test_markers_survive_until_the_context_resets(self):
        target = {"hook_event_name": "PreToolUse", "session_id": "entry-reset", "tool_name": "Edit", "tool_input": {"file_path": "D:/P/docs/NEXT.md"}}
        self.assertIn("ponytail", self.read_output(target)["hookSpecificOutput"]["permissionDecisionReason"])
        self.assertIsNone(self.read_output({"hook_event_name": "PostToolUse", "session_id": "entry-reset", "tool_name": "Skill", "tool_input": {"skill": "ponytail"}}))
        self.assertIsNone(self.read_output(target))
        self.assertIsNone(self.read_output({"hook_event_name": "preCompact", "session_id": "entry-reset", "trigger": "auto"}))
        self.assertIn("ponytail", self.read_output(target)["hookSpecificOutput"]["permissionDecisionReason"])

    def test_agent_start_adds_context_within_the_length_cap(self):
        """SubagentStart 가 넣는 글은 10,000 자를 넘으면 앞머리만 전해진다 — 작업 규칙이 잘린 채 도는 일이 없게 길이를 본다."""
        with open(hook_policy.RULES_PATH, encoding="utf-8") as stream:
            editors = json.load(stream)["_subagentStart"]["editors"]
        for agent_type in editors["agentTypes"] + ["scout"]:
            output = self.read_output({"hook_event_name": "SubagentStart", "agent_id": "a1", "agent_type": agent_type})
            self.assertEqual(set(output), {"hookSpecificOutput"})
            self.assertEqual(set(output["hookSpecificOutput"]), {"hookEventName", "additionalContext"})
            self.assertEqual(output["hookSpecificOutput"]["hookEventName"], "SubagentStart")
            context = output["hookSpecificOutput"]["additionalContext"]
            self.assertLessEqual(len(context), 10000, agent_type)
            self.assertEqual("C++17" in context, agent_type in editors["agentTypes"], agent_type)

    def test_stop_blocks_with_a_top_level_decision(self):
        english = "This is an English reply that goes on for a good while to pass the minimum letters rule."
        output = self.read_output({"hook_event_name": "Stop", "stop_hook_active": False, "last_assistant_message": english})
        self.assertEqual(set(output), {"decision", "reason"})
        self.assertEqual(output["decision"], "block")
        self.assertIn("한국어가 아니다", output["reason"])
        self.assertIsNone(self.read_output({"hook_event_name": "Stop", "stop_hook_active": True, "last_assistant_message": english}))
        self.assertIsNone(self.read_output({"hook_event_name": "Stop", "last_assistant_message": "테스트 44 개를 돌렸고 모두 통과했습니다."}))

    def test_stop_reads_the_session_log_when_the_reply_is_not_in_the_input(self):
        """`last_assistant_message` 가 없는 판에서는 기록의 마지막 어시스턴트 글을 본다(도구 호출만 있는 메시지는 건너뛴다)."""
        transcript = os.path.join(self.environment["TMPDIR"], "transcript.jsonl")
        lines = [{"type": "user", "message": {"content": "질문"}},
                 {"type": "assistant", "message": {"content": [{"type": "text", "text": "나머지 파일은 확인하지 못했습니다."}]}},
                 {"type": "assistant", "message": {"content": [{"type": "tool_use", "name": "Read"}]}}]
        with open(transcript, "w", encoding="utf-8") as stream:
            stream.write("\n".join(json.dumps(line, ensure_ascii=False) for line in lines) + "\n깨진 줄\n")
        output = self.read_output({"hook_event_name": "Stop", "transcript_path": transcript})
        self.assertEqual(output["decision"], "block")
        self.assertIn("확인하지 못했", output["reason"])

    def test_unknown_event_or_broken_input_is_a_visible_error(self):
        """맡지 않는 사건 · 읽지 못한 입력을 종료 코드 0 으로 넘기면 훅이 꺼진 줄 모른다. 막지 않는 오류(종료 코드 1, 출력 없음)로 기록에 알림을 남긴다."""
        for payload in ({"hook_event_name": "SessionStart"}, {}, b"", b"[1, 2]", b"{ broken"):
            result = self.run_entry(payload)
            self.assertEqual((result.returncode, result.stdout), (1, b""), payload)
            self.assertTrue(result.stderr, payload)


class HookRegistrationTest(unittest.TestCase):
    """`.claude/settings.json` 의 훅 등록이 진입점 · 규칙 표와 어긋나지 않는다 — 어긋나면 그 사건 · 도구의 규칙이 알림 없이 꺼진다."""

    def setUp(self):
        folder = Path(__file__).resolve().parent
        self.hooks = json.loads((folder.parent / "settings.json").read_text(encoding="utf-8"))["hooks"]
        self.table = json.loads((folder / "HookRules.json").read_text(encoding="utf-8"))

    @staticmethod
    def is_matched(matcher, tool):
        """훅 문서 "Matcher patterns": 비었거나 `*` 면 모두, 글자 · 숫자 · `_` · `-` · 공백 · `,` · `|` 뿐이면 정확한 이름 목록, 그 밖은 앵커 없는 정규식이다."""
        if matcher in ("", "*"):
            return True
        if re.fullmatch(r"[A-Za-z0-9_\- ,|]*", matcher):
            return tool in [name.strip() for name in re.split(r"[|,]", matcher)]
        return re.search(matcher, tool) is not None

    def is_covered(self, event, tool):
        return any(self.is_matched(entry.get("matcher", ""), tool) for entry in self.hooks[event])

    def test_every_registered_event_runs_the_one_entry(self):
        self.assertEqual(set(self.hooks), set(hook_policy.HANDLERS))
        for event, entries in self.hooks.items():
            for entry in entries:
                self.assertEqual([hook["command"] for hook in entry["hooks"]], ['py -3 -I -S "$CLAUDE_PROJECT_DIR/.claude/hooks/hook_entry.py"'], event)
        self.assertTrue(Path(__file__).with_name("hook_entry.py").is_file())

    def test_registered_tools_cover_every_tool_the_rules_name(self):
        """규칙이 이름 붙인 도구는 PreToolUse 매처가, 표지를 남기는 도구는 PostToolUse 매처가 덮는다. MCP 도구(`mcp__<서버>__<도구>`)도 이름으로 맞추는 보통 도구라 매처에 없으면 그 규칙은 돌지 않는다."""
        rules = self.table["_rules"]
        for rule in rules:
            for tool in rule["tools"]:
                self.assertTrue(self.is_covered("PreToolUse", tool), (rule["name"], tool))
        self.assertIn("mcp__mcp-windbg__run_cdb_command", [tool for rule in rules for tool in rule["tools"]])   # MCP 도구에 건 규칙이 실제로 이 검사를 지난다
        for event in ("PreToolUse", "PostToolUse"):   # `.*` 없이 서버 이름만 적은 매처는 정확한 이름으로 비교돼 아무 도구에도 맞지 않는다
            for entry in self.hooks[event]:
                self.assertFalse("mcp__" in entry["matcher"] and re.fullmatch(r"[A-Za-z0-9_\- ,|]*", entry["matcher"]), entry["matcher"])
        marker_tools = ("Skill", "Read", "Bash", "PowerShell", "advisor", "mcp__codegraph__codegraph_explore", "mcp__codegraph__codegraph_callers")
        for tool in marker_tools:
            self.assertTrue(self.is_covered("PostToolUse", tool), tool)
        for entry in self.table["_markers"]:   # 새 표지 도구는 위 목록과 매처에 함께 올린다
            if entry.get("tool"):
                self.assertTrue(any(re.search(entry["tool"], tool) for tool in marker_tools), entry["marker"])


if __name__ == "__main__":
    unittest.main()
