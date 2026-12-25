"""
Scripts/lint/rules/code_patterns/imgui_calls.py

에디터 코드(`/Editor/` 아래)가 ImGui 의 입력 · 팝업 · 툴팁 · 끌어 놓기 함수, 이름표 받는 위젯, 손으로 짝 맞추는 Push · Begin, 노드 캔버스 지우기 구간을 직접 부르는 꼴을 막는다.
묶음마다 그 함수를 감싸는 파일만 받지 않는다(`IMGUI_CALL_OWNERS`) — 한 묶음의 감싼 파일도 다른 묶음은 부르지 못한다.
형식으로 못 막는 까닭: ImGui 는 외부 라이브러리의 자유 함수다. 다시 선언해 `[[deprecated]]` 로 막는 가드 헤더는 강제 include 를 요구하고(없애기로 했다), 선언 서명이 글자까지
맞아야 해서 ImGui 를 올려 서명이 바뀌면 새 오버로드 선언이 되어 금지가 조용히 풀린다. 이름으로 보면 오버로드 · 서명과 무관하다.

  py -3 -m Scripts lint code-patterns [--self-check]
"""

from __future__ import annotations

import re
from collections.abc import Mapping

from common.cpp_text import CPP_COMMENT, get_line_of
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT
from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope

# 묶음 → 그 함수를 감싸는 파일(직접 불러도 되는 곳)
IMGUI_CALL_OWNERS = {
    "input": ("Source/Editor/Common/Input/EditorInputGUI.cpp", "Source/Editor/Common/Backend/ImGuiKeyForward.cpp"),
    "widget": ("Source/Editor/Common/Widgets/EditorWidgets.cpp",),
    "chrome": ("Source/Editor/Common/GUI/EditorChrome.cpp",),   # 묶음 · 끄기 · 들여쓰기를 감싸는 형식(EditorChrome · ScopedEditorChrome)의 파일
    "nodeGraph": ("Source/Editor/Common/Widgets/EditorNodeGraph.cpp",),
}

# (묶음, 대신 쓸 것, `ImGui::` 함수 이름들)
IMGUI_BANNED = (
    ("input", "에디터 입력 맵(EditorInputActionSubsystem)이나 EditorInputGUI(Common/Input)",
        "IsKeyPressed IsKeyDown IsKeyReleased IsKeyChordPressed Shortcut IsMouseClicked IsMouseReleased IsMouseDoubleClicked IsItemClicked BeginPopupContextItem "
        "BeginPopupContextWindow BeginPopupContextVoid OpenPopup OpenPopupOnItemClick BeginDragDropSource SetDragDropPayload BeginDragDropTarget AcceptDragDropPayload "
        "EndDragDropSource EndDragDropTarget OpenPopupEx BeginDragDropTargetCustom BeginDragDropTargetViewport "),
    ("input", "EditorInputGUI::beginPopup · beginSizedPopup · beginModal(ScopedEditorPopup 가 닫는다)",
        "BeginPopup BeginPopupModal EndPopup BeginPopupEx BeginPopupMenuEx "),
    ("input", "EditorWidgets::drawTooltip · showTooltip, EditorInputGUI::beginItemTooltip · beginTooltip",
        "BeginTooltip BeginItemTooltip EndTooltip SetTooltip SetTooltipV SetItemTooltip SetItemTooltipV BeginTooltipEx "),
    ("widget", "EditorWidgets 의 inputInt · dragFloat · sliderFloat · combo · beginCombo …('##' EditorWidgetID)",
        "BeginCombo EndCombo Combo DragFloat DragFloat2 DragFloat3 DragFloat4 DragFloatRange2 DragInt DragInt2 DragInt3 DragInt4 DragIntRange2 DragScalar DragScalarN SliderFloat "
        "SliderFloat2 SliderFloat3 SliderFloat4 SliderAngle SliderInt SliderInt2 SliderInt3 SliderInt4 SliderScalar SliderScalarN VSliderFloat VSliderInt VSliderScalar InputText "
        "InputTextMultiline InputTextWithHint InputFloat InputFloat2 InputFloat3 InputFloat4 InputInt InputInt2 InputInt3 InputInt4 InputDouble InputScalar InputScalarN ColorEdit3 "
        "ColorEdit4 ColorPicker3 ColorPicker4 BeginListBox EndListBox ListBox InputTextEx TempInputText TempInputScalar "),
    ("widget", "EditorWidgets::beginHeaderTable · beginTable(ScopedEditorTable 가 닫는다)",
        "BeginTable EndTable BeginTableEx TableSetupColumn "),
    ("widget", "EditorWidgets::drawButton(EditorButtonDesc)",
        "Button SmallButton ArrowButton ImageButton ButtonEx ImageButtonEx ArrowButtonEx "),
    ("widget", "EditorWidgets::drawToggle(EditorToggleDesc)",
        "Checkbox CheckboxFlags RadioButton "),
    ("widget", "EditorWidgets::drawSelectable · drawMenuItem(명령은 EditorCommandGUI::drawCommandMenuItem)",
        "Selectable MenuItem MenuItemEx "),
    ("widget", "EditorWidgets::drawTreeNode · beginMenu · beginMainMenuBar",
        "TreeNode TreeNodeV TreeNodeEx TreeNodeExV TreePush TreePop CollapsingHeader BeginMenu EndMenu BeginMainMenuBar EndMainMenuBar TreeNodeBehavior TreePushOverrideID "
        "BeginMenuEx "),
    ("widget", "EditorWidgets::beginTabBar · beginTabItem",
        "BeginTabBar EndTabBar BeginTabItem EndTabItem "),
    ("widget", "ScopedEditorStyle(begin · end 를 나누면 pushDetached · popDetached)",
        "PushStyleColor PopStyleColor PushStyleVar PushStyleVarX PushStyleVarY PopStyleVar PushFont PopFont PushTextWrapPos PopTextWrapPos PushItemWidth PopItemWidth "
        "PushMultiItemsWidths "),
    ("widget", "EditorWidgets::beginChild · EditorChrome::beginSection",
        "BeginChild EndChild BeginChildEx "),
    ("widget", "ScopedEditorID(PushID 와 같은 인자)",
        "PushID PopID PushOverrideID "),
    ("chrome", "EditorChrome::beginGroup · beginDisabled · beginIndent",
        "BeginGroup EndGroup BeginDisabled EndDisabled Indent Unindent "),
)

IMGUI_PATTERNS = tuple((group, hint, re.compile(r"\bImGui\s*::\s*(" + "|".join(names.split()) + r")\b")) for group, hint, names in IMGUI_BANNED) + (
    ("nodeGraph", "EditorNodeGraph::collectRemovals", re.compile(r"\b(BeginDelete)\s*\(")),)
# 이름 앞의 `ImGui::` 를 없애는 꼴 — 위 판정이 보지 못한다.
IMGUI_ALIAS_PATTERN = re.compile(r"\busing\s+namespace\s+(?:::)?ImGui\b|\bnamespace\s+\w+\s*=\s*(?:::)?ImGui\b|\busing\s+(?:::)?ImGui\s*::|\bnamespace\s+ImGui\s*\{")


def _find_problems_in_text(path: str, text: str) -> list[str]:
    code = CPP_COMMENT.sub(lambda match: "\n" * match.group(0).count("\n"), text)   # 줄 번호를 지킨다. 전처리 줄(매크로 몸)은 남긴다
    list_problem = [f"{path}:{get_line_of(code, match.start())}: ImGui::{match.group(1)} 를 직접 부른다 — {hint}"
                    for group, hint, pattern in IMGUI_PATTERNS if path not in IMGUI_CALL_OWNERS[group] for match in pattern.finditer(code)]
    return list_problem + [f"{path}:{get_line_of(code, match.start())}: ImGui 이름공간을 연다 — `ImGui::` 를 붙여 부른다(금지 판정이 그 접두를 본다)"
                           for match in IMGUI_ALIAS_PATTERN.finditer(code)]


class ImGuiCallsPart(RulePart):
    key = "imguiCalls"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_problems_in_text(file.path, file.text) if "/Editor/" in file.path else []

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        missing = [f"{owner}: 없는 파일 — IMGUI_CALL_OWNERS 를 고친다" for owners in IMGUI_CALL_OWNERS.values() for owner in owners if not (self.root / owner).is_file()]
        return [problem for list_found in found.values() for problem in list_found] + missing

    def self_check(self) -> None:
        panel = "Source/Editor/Panels/a.cpp"
        for call in ("ImGui::IsKeyDown( k );", "ImGui::OpenPopup( id );", "ImGui::BeginTooltip();", "ImGui::Button( l );", "ImGui::PushID( 1 );", "auto f = &ImGui::Checkbox;", "ed::BeginDelete();"):
            assert len(_find_problems_in_text(panel, call)) == 1, call
        input_file, widget_file, node_file = IMGUI_CALL_OWNERS["input"][0], IMGUI_CALL_OWNERS["widget"][0], IMGUI_CALL_OWNERS["nodeGraph"][0]
        assert _find_problems_in_text(input_file, "ImGui::IsKeyDown( k );") == [] and len(_find_problems_in_text(input_file, "ImGui::Button( l );")) == 1, "입력 어댑터는 위젯을 못 부른다"
        assert _find_problems_in_text(widget_file, "ImGui::Button( l );") == [] and len(_find_problems_in_text(widget_file, "ImGui::IsKeyDown( k );")) == 1, "위젯 파일은 입력을 못 읽는다"
        assert _find_problems_in_text(node_file, "ed::BeginDelete();") == [] and len(_find_problems_in_text(node_file, "ImGui::Button( l );")) == 1
        for alias in ("using namespace ImGui;", "namespace gui = ImGui;", "using ImGui::Button;", "namespace ImGui {"):
            assert _find_problems_in_text(panel, alias), alias
        assert _find_problems_in_text(panel, "// ImGui::Button\n/* ImGui::PushID */\nImGui::InvisibleButton( l, s ); EditorWidgets::drawButton( d ); ImGui::ComboBoxLike();") == []
        assert len(_find_problems_in_text(panel, "#define SW_X() ImGui::Button( \"a\" )")) == 1, "매크로 몸도 본다"
