/**
 * @file EditorImGuiInputGuard.h
 * @brief 에디터 코드 전체(에디터 모듈의 모든 부분 · 에디터 확장 모듈)에서 imgui.h 끝에 붙는 헤더입니다. ImGui 입력 · 팝업 · 툴팁 · 끌어 놓기 함수, 노드 캔버스 지우기 구간, 이름표 받는 입력 위젯 · 콤보 · 목록 상자 · 표의 열기와 닫기 · 단추 · 체크 상자 · 라디오 · 선택 행 · 메뉴 항목 · 주 메뉴 막대 · 탭 · 스타일 색과 값 · 글꼴 · 줄바꿈 폭 · 자식 창 · id 스택 · 묶음 · 막힘 · 들여쓰기(아래 절)를 `[[deprecated]]` 로 다시 선언합니다.
 * @details CMake 가 ImGui 의 사용자 헤더 자리(`IMGUI_INCLUDE_IMGUI_USER_H` + `IMGUI_USER_H_FILENAME`)에 이 파일을 두고 사용 중단 경고를 오류로 올린다
 *          (`sw_apply_editor_input_guard`, 끄는 옵션 없음). imgui.h 가 선언을 다 마친 뒤에 붙으므로 이 파일은 imgui.h 를 include 하지 않는다.
 *          에디터 코드가 아래 함수를 부르면 컴파일이 멈춘다. 대신 쓸 곳: 단축키 · 단추 · 몸짓은 에디터 입력 맵(`EditorInputActionSubsystem`, `editor.input.xml`),
 *          맥락 메뉴 · 끌어 놓기 · 포인터 · 글 칸의 편집 키는 `EditorInputGUI`(`Common/Input`).
 *          금지를 받지 않는 곳은 ImGui 를 직접 부르는 두 파일뿐이다 — 어댑터(`Common/Input/EditorInputGUI.cpp`)와 ImGui 키를 엔진 입력으로 옮기는
 *          `Common/Backend/ImGuiKeyForward.cpp`. 둘에만 CMake 가 소스 속성으로 `SW_EDITOR_INPUT_ADAPTER=1` 을 준다(`sw_apply_editor_input_guard`, 유니티 묶음 · PCH 에서 빠진다).
 *          나머지 파일은 강제 포함한 `EditorImGuiInputGuardMacros.h` 가 0 으로 정해 두어, 소스 안에서 1 로 정의하면 다시 정의 오류(`-Werror=macro-redefined`)로 멈춘다.
 *          imgui_internal.h 의 다른 겹(키 주인 · 입력 플래그를 받는 것)과 그 밖의 여는 길(`OpenPopupEx` · `Shortcut` · `BeginDragDropTargetCustom` …)도 막는다.
 *          C++ 는 앞서 선언한 함수를 속성을 붙여 다시 선언하는 것을 허용한다(기본 인자는 다른 선언의 것을 쓰므로 여기서 적지 않는다).
 */
#pragma once

// imgui.h 끝에서만 뜻이 있다(선언을 다시 하므로). 그 밖에서 읽히면(헤더 단독 검사) · 어댑터 파일이면 아무것도 하지 않는다.
#if defined( IMGUI_VERSION )
    #include "Core/Foundation/TypeAliases.h"
#endif

#if defined( IMGUI_VERSION ) && SW_EDITOR_INPUT_ADAPTER == 0

    #define SW_EDITOR_INPUT_GUARD_MESSAGE "editor code does not read ImGui input directly - use the editor input map (EditorInputActionSubsystem) or EditorInputGUI (Common/Input)"

struct ImRect; // imgui_internal.h 의 사각형(BeginDragDropTargetCustom)

namespace ImGui
{
    // imgui.h
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsKeyPressed( ImGuiKey key, bool repeat );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsKeyDown( ImGuiKey key );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsKeyReleased( ImGuiKey key );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsKeyChordPressed( ImGuiKeyChord key_chord );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                Shortcut( ImGuiKeyChord key_chord, ImGuiInputFlags flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsMouseClicked( ImGuiMouseButton button, bool repeat );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsMouseReleased( ImGuiMouseButton button );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsMouseDoubleClicked( ImGuiMouseButton button );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                IsItemClicked( ImGuiMouseButton mouse_button );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                BeginPopupContextItem( const utf8* str_id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                BeginPopupContextWindow( const utf8* str_id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                BeginPopupContextVoid( const utf8* str_id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                OpenPopup( const utf8* str_id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                OpenPopup( ImGuiID id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                OpenPopupOnItemClick( const utf8* str_id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                BeginDragDropSource( ImGuiDragDropFlags flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                SetDragDropPayload( const utf8* type, const void* data, size_t sz, ImGuiCond cond );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool                BeginDragDropTarget();
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API const ImGuiPayload* AcceptDragDropPayload( const utf8* type, ImGuiDragDropFlags flags );
    // 끌어 놓기 원본 · 놓을 자리의 짝 — 어댑터가 범위(`EditorPopupScope`)로 닫는다.
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API void EndDragDropSource();
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API void EndDragDropTarget();

    // imgui_internal.h 의 다른 겹 — 키 주인(owner_id) · 입력 플래그를 받는다. 이 선언이 먼저라 뒤의 선언이 기본 인자를 더해도 사용 중단은 남는다.
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsKeyDown( ImGuiKey key, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsKeyPressed( ImGuiKey key, ImGuiInputFlags flags, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsKeyReleased( ImGuiKey key, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsKeyChordPressed( ImGuiKeyChord key_chord, ImGuiInputFlags flags, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool Shortcut( ImGuiKeyChord key_chord, ImGuiInputFlags flags, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsMouseClicked( ImGuiMouseButton button, ImGuiInputFlags flags, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsMouseReleased( ImGuiMouseButton button, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool IsMouseDoubleClicked( ImGuiMouseButton button, ImGuiID owner_id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool OpenPopupEx( ImGuiID id, ImGuiPopupFlags popup_flags );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool BeginDragDropTargetCustom( const ImRect& bb, ImGuiID id );
    [[deprecated( SW_EDITOR_INPUT_GUARD_MESSAGE )]] IMGUI_API bool BeginDragDropTargetViewport( ImGuiViewport* viewport, const ImRect* p_bb );

    // 팝업 열기 · 닫기 짝 — `BeginPopup*` 이 true 일 때만 `EndPopup` 을 불러야 한다. 짝을 범위 형식(`EditorPopupScope`)이 부르는 `EditorInputGUI::beginPopup` · `beginSizedPopup` · `beginModal` 만 연다.
    #define SW_EDITOR_POPUP_GUARD_MESSAGE "editor code does not call ImGui popups directly - use EditorInputGUI::beginPopup / beginSizedPopup / beginModal (EditorPopupScope ends the popup)"
    [[deprecated( SW_EDITOR_POPUP_GUARD_MESSAGE )]] IMGUI_API bool BeginPopup( const utf8* str_id, ImGuiWindowFlags flags );
    [[deprecated( SW_EDITOR_POPUP_GUARD_MESSAGE )]] IMGUI_API bool BeginPopupModal( const utf8* name, bool* p_open, ImGuiWindowFlags flags );
    [[deprecated( SW_EDITOR_POPUP_GUARD_MESSAGE )]] IMGUI_API void EndPopup();
    // imgui_internal.h 의 팝업 겹
    [[deprecated( SW_EDITOR_POPUP_GUARD_MESSAGE )]] IMGUI_API bool BeginPopupEx( ImGuiID id, ImGuiWindowFlags extra_window_flags );
    [[deprecated( SW_EDITOR_POPUP_GUARD_MESSAGE )]] IMGUI_API bool BeginPopupMenuEx( ImGuiID id, const utf8* label, ImGuiWindowFlags extra_window_flags );

    // 툴팁 — `BeginTooltip` 이 true 일 때만 `EndTooltip` 을 부른다. 호버 판정(막힌 항목 포함 · 짧은 지연)과 줄바꿈 폭을 툴팁마다 따로 맞추면 갈린다.
    // 글 한 줄은 `EditorWidgets::drawTooltip` · `showTooltip`, 꾸민 툴팁은 범위(`EditorPopupScope`)를 돌려주는 `EditorInputGUI::beginItemTooltip` · `beginTooltip` 만 연다.
    #define SW_EDITOR_TOOLTIP_GUARD_MESSAGE "editor code does not call ImGui tooltips directly - use EditorWidgets::drawTooltip / showTooltip, or EditorInputGUI::beginItemTooltip / beginTooltip (EditorPopupScope ends the tooltip)"
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API bool BeginTooltip();
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API bool BeginItemTooltip();
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API void EndTooltip();
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API void SetTooltip( const utf8* fmt, ... );
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API void SetTooltipV( const utf8* fmt, va_list args );
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API void SetItemTooltip( const utf8* fmt, ... );
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API void SetItemTooltipV( const utf8* fmt, va_list args );
    // imgui_internal.h 의 툴팁 겹
    [[deprecated( SW_EDITOR_TOOLTIP_GUARD_MESSAGE )]] IMGUI_API bool BeginTooltipEx( int tooltip_flags, ImGuiWindowFlags extra_window_flags ); // ImGuiTooltipFlags(int, imgui_internal.h)
} // namespace ImGui

#endif // defined( IMGUI_VERSION ) && SW_EDITOR_INPUT_ADAPTER == 0

// 노드 캔버스 지우기 구간(imgui-node-editor `BeginDelete`)은 `EditorNodeGraph::collectRemovals` 한 곳만 연다 — 패널마다 손 구간을 두면 링크 거절 · 주석 노드 가르기가
// 갈린다. 이 선언이 imgui_node_editor.h 의 선언보다 먼저라(그 헤더가 imgui.h 를 먼저 끌어 온다) 뒤의 선언도 사용 중단을 잇는다. 정적 라이브러리라 API 매크로는 비어 있다.
// 받지 않는 곳은 `Common/Widgets/EditorNodeGraph.cpp` 하나다 — CMake 가 그 파일에만 `SW_EDITOR_NODE_GRAPH_ADAPTER=1` 을 준다(`EditorImGuiInputGuardMacros.h` 와 같은 방식).
#if defined( IMGUI_VERSION ) && SW_EDITOR_NODE_GRAPH_ADAPTER == 0
namespace ax::NodeEditor
{
    [[deprecated( "editor code does not open the node canvas delete pass - use EditorNodeGraph::collectRemovals" )]] bool BeginDelete();
} // namespace ax::NodeEditor
#endif // defined( IMGUI_VERSION ) && SW_EDITOR_NODE_GRAPH_ADAPTER == 0

// 입력 위젯 — 에디터 코드는 ImGui 의 이름표 받는 입력 위젯을 직접 부르지 않는다. `EditorWidgets` 의 감싼 함수가 숨은 id 형식(`EditorWidgetID`)만 받아
// 보이는 이름표가 칸 오른쪽에 붙을 수 없다. 감싼 함수를 정의하는 `Common/Widgets/EditorWidgets.cpp` 만 CMake 가 준 `SW_EDITOR_WIDGET_ADAPTER=1` 로 이 절을 받지 않는다(`EditorImGuiInputGuardMacros.h` 와 같은 방식).
#if defined( IMGUI_VERSION ) && SW_EDITOR_WIDGET_ADAPTER == 0

    #define SW_EDITOR_WIDGET_GUARD_MESSAGE "editor code does not call ImGui input widgets directly - use EditorWidgets::inputInt / dragFloat / sliderFloat / combo / beginCombo ... with a '##' EditorWidgetID and draw the label first"

struct ImRect; // imgui_internal.h 의 사각형(TempInputText · TempInputScalar)

namespace ImGui
{
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool BeginCombo( const utf8* label, const utf8* preview_value, ImGuiComboFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API void EndCombo(); // 짝은 `EditorWidgets::beginCombo` 가 돌려준 범위(`EditorMenuScope`)가 부른다
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool Combo( const utf8* label, int* current_item, const utf8* const items[], int items_count, int popup_max_height_in_items );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool Combo( const utf8* label, int* current_item, const utf8* items_separated_by_zeros, int popup_max_height_in_items );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool Combo( const utf8* label, int* current_item, const utf8* ( *getter )( void* user_data, int index ), void* user_data, int items_count, int popup_max_height_in_items );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragFloat( const utf8* label, float* v, float v_speed, float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragFloat2( const utf8* label, float v[2], float v_speed, float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragFloat3( const utf8* label, float v[3], float v_speed, float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragFloat4( const utf8* label, float v[4], float v_speed, float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragFloatRange2( const utf8* label, float* v_current_min, float* v_current_max, float v_speed, float v_min, float v_max, const utf8* format, const utf8* format_max, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragInt( const utf8* label, int* v, float v_speed, int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragInt2( const utf8* label, int v[2], float v_speed, int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragInt3( const utf8* label, int v[3], float v_speed, int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragInt4( const utf8* label, int v[4], float v_speed, int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragIntRange2( const utf8* label, int* v_current_min, int* v_current_max, float v_speed, int v_min, int v_max, const utf8* format, const utf8* format_max, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragScalar( const utf8* label, ImGuiDataType data_type, void* p_data, float v_speed, const void* p_min, const void* p_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool DragScalarN( const utf8* label, ImGuiDataType data_type, void* p_data, int components, float v_speed, const void* p_min, const void* p_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderFloat( const utf8* label, float* v, float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderFloat2( const utf8* label, float v[2], float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderFloat3( const utf8* label, float v[3], float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderFloat4( const utf8* label, float v[4], float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderAngle( const utf8* label, float* v_rad, float v_degrees_min, float v_degrees_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderInt( const utf8* label, int* v, int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderInt2( const utf8* label, int v[2], int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderInt3( const utf8* label, int v[3], int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderInt4( const utf8* label, int v[4], int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderScalar( const utf8* label, ImGuiDataType data_type, void* p_data, const void* p_min, const void* p_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool SliderScalarN( const utf8* label, ImGuiDataType data_type, void* p_data, int components, const void* p_min, const void* p_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool VSliderFloat( const utf8* label, const ImVec2& size, float* v, float v_min, float v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool VSliderInt( const utf8* label, const ImVec2& size, int* v, int v_min, int v_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool VSliderScalar( const utf8* label, const ImVec2& size, ImGuiDataType data_type, void* p_data, const void* p_min, const void* p_max, const utf8* format, ImGuiSliderFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputText( const utf8* label, utf8* buffer, size_t buffer_size, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputTextMultiline( const utf8* label, utf8* buffer, size_t buffer_size, const ImVec2& size, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputTextWithHint( const utf8* label, const utf8* hint, utf8* buffer, size_t buffer_size, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputFloat( const utf8* label, float* v, float step, float step_fast, const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputFloat2( const utf8* label, float v[2], const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputFloat3( const utf8* label, float v[3], const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputFloat4( const utf8* label, float v[4], const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputInt( const utf8* label, int* v, int step, int step_fast, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputInt2( const utf8* label, int v[2], ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputInt3( const utf8* label, int v[3], ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputInt4( const utf8* label, int v[4], ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputDouble( const utf8* label, double* v, double step, double step_fast, const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputScalar( const utf8* label, ImGuiDataType data_type, void* p_data, const void* p_step, const void* p_step_fast, const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputScalarN( const utf8* label, ImGuiDataType data_type, void* p_data, int components, const void* p_step, const void* p_step_fast, const utf8* format, ImGuiInputTextFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool ColorEdit3( const utf8* label, float col[3], ImGuiColorEditFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool ColorEdit4( const utf8* label, float col[4], ImGuiColorEditFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool ColorPicker3( const utf8* label, float col[3], ImGuiColorEditFlags flags );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool ColorPicker4( const utf8* label, float col[4], ImGuiColorEditFlags flags, const float* ref_col );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool BeginListBox( const utf8* label, const ImVec2& size );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API void EndListBox(); // 짝은 `EditorWidgets::beginListBox` 의 범위(`EditorMenuScope`)가 부른다
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool ListBox( const utf8* label, int* current_item, const utf8* const items[], int items_count, int height_in_items );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool ListBox( const utf8* label, int* current_item, const utf8* ( *getter )( void* user_data, int index ), void* user_data, int items_count, int height_in_items );

    // imgui_internal.h 의 이름표 받는 입력 겹 — 공개 위젯을 막아도 이 길로 같은 칸을 그릴 수 있다.
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool InputTextEx( const utf8* label, const utf8* hint, utf8* buffer, int buffer_size, const ImVec2& size_argument, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool TempInputText( const ImRect& bb, ImGuiID id, const utf8* label, utf8* buffer, size_t buffer_size, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data );
    [[deprecated( SW_EDITOR_WIDGET_GUARD_MESSAGE )]] IMGUI_API bool TempInputScalar( const ImRect& bb, ImGuiID id, const utf8* label, ImGuiDataType data_type, void* p_data, const utf8* format, const void* p_clamp_min, const void* p_clamp_max );

    // 표 열기 · 열 설정 — 열 수와 `TableSetupColumn` 줄 수가 갈리면 ImGui 가 단언으로 멈추고, 고정 폭에 DPI 배율을 곱하는 일이 부르는 쪽마다 갈렸다.
    // 열 목록 하나가 둘을 정하는 `EditorWidgets::beginTable` · `beginHeaderTable` 만 연다. 닫기는 그 범위(`EditorTableScope`)가 열렸을 때만 한다.
    #define SW_EDITOR_TABLE_GUARD_MESSAGE "editor code does not open or end ImGui tables directly - use EditorWidgets::beginHeaderTable / beginTable with an EditorTableColumn list (EditorTableScope ends the table)"
    [[deprecated( SW_EDITOR_TABLE_GUARD_MESSAGE )]] IMGUI_API bool BeginTable( const utf8* str_id, int columns, ImGuiTableFlags flags, const ImVec2& outer_size, float inner_width );
    [[deprecated( SW_EDITOR_TABLE_GUARD_MESSAGE )]] IMGUI_API void EndTable();
    [[deprecated( SW_EDITOR_TABLE_GUARD_MESSAGE )]] IMGUI_API bool BeginTableEx( const utf8* name, ImGuiID id, int columns_count, ImGuiTableFlags flags, const ImVec2& outer_size, float inner_width );
    [[deprecated( SW_EDITOR_TABLE_GUARD_MESSAGE )]] IMGUI_API void TableSetupColumn( const utf8* label, ImGuiTableColumnFlags flags, float init_width_or_weight, ImGuiID user_id );

    // 단추 — 막힌 단추의 까닭 툴팁 · 단축키 줄 · 토글 바탕을 단추마다 따로 맞추면 갈린다. `EditorWidgets::drawButton( EditorButtonDesc )` 만 연다.
    // `InvisibleButton` 은 캔버스 맞힘 영역이라 단추가 아니다.
    #define SW_EDITOR_BUTTON_GUARD_MESSAGE "editor code does not call ImGui buttons directly - use EditorWidgets::drawButton with an EditorButtonDesc (shape: EditorButtonShape)"
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool Button( const utf8* label, const ImVec2& size );
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool SmallButton( const utf8* label );
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool ArrowButton( const utf8* str_id, ImGuiDir dir );
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool ImageButton( const utf8* str_id, ImTextureRef texture_ref, const ImVec2& image_size, const ImVec2& uv0, const ImVec2& uv1, const ImVec4& bg_col, const ImVec4& tint_col );
    // imgui_internal.h 의 단추 겹 — 공개 단추를 막아도 이 길로 같은 단추를 그릴 수 있다.
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool ButtonEx( const utf8* label, const ImVec2& size_argument, ImGuiButtonFlags flags );
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool ImageButtonEx( ImGuiID id, ImTextureRef texture_ref, const ImVec2& image_size, const ImVec2& uv0, const ImVec2& uv1, const ImVec4& bg_col, const ImVec4& tint_col, ImGuiButtonFlags flags );
    [[deprecated( SW_EDITOR_BUTTON_GUARD_MESSAGE )]] IMGUI_API bool ArrowButtonEx( const utf8* str_id, ImGuiDir dir, ImVec2 size_argument, ImGuiButtonFlags flags );

    // 체크 상자 · 라디오 — 툴팁 · 막힘 까닭을 단추와 같은 규칙으로 그리는 `EditorWidgets::drawToggle( EditorToggleDesc )` 만 연다.
    #define SW_EDITOR_TOGGLE_GUARD_MESSAGE "editor code does not call ImGui checkboxes or radio buttons directly - use EditorWidgets::drawToggle with an EditorToggleDesc (shape: EditorToggleShape)"
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool Checkbox( const utf8* label, bool* v );
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool CheckboxFlags( const utf8* label, int* flags, int flags_value );
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool CheckboxFlags( const utf8* label, unsigned int* flags, unsigned int flags_value );
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool CheckboxFlags( const utf8* label, ImS64* flags, ImS64 flags_value );
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool CheckboxFlags( const utf8* label, ImU64* flags, ImU64 flags_value );
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool RadioButton( const utf8* label, bool active );
    [[deprecated( SW_EDITOR_TOGGLE_GUARD_MESSAGE )]] IMGUI_API bool RadioButton( const utf8* label, int* v, int v_button );

    // 선택 행 · 메뉴 항목도 단추처럼 막힘 까닭 툴팁 · 단축키 칸을 한 곳에서 맞춘다. `EditorWidgets::drawSelectable` · `drawMenuItem` 만 연다(명령 메뉴는 `EditorCommandGUI::drawCommandMenuItem`).
    #define SW_EDITOR_SELECTABLE_GUARD_MESSAGE "editor code does not call ImGui selectables or menu items directly - use EditorWidgets::drawSelectable / drawMenuItem (commands: EditorCommandGUI::drawCommandMenuItem)"
    [[deprecated( SW_EDITOR_SELECTABLE_GUARD_MESSAGE )]] IMGUI_API bool Selectable( const utf8* label, bool selected, ImGuiSelectableFlags flags, const ImVec2& size );
    [[deprecated( SW_EDITOR_SELECTABLE_GUARD_MESSAGE )]] IMGUI_API bool Selectable( const utf8* label, bool* p_selected, ImGuiSelectableFlags flags, const ImVec2& size );
    [[deprecated( SW_EDITOR_SELECTABLE_GUARD_MESSAGE )]] IMGUI_API bool MenuItem( const utf8* label, const utf8* shortcut, bool selected, bool enabled );
    [[deprecated( SW_EDITOR_SELECTABLE_GUARD_MESSAGE )]] IMGUI_API bool MenuItem( const utf8* label, const utf8* shortcut, bool* p_selected, bool enabled );
    // imgui_internal.h 의 메뉴 항목 겹(아이콘 칸)
    [[deprecated( SW_EDITOR_SELECTABLE_GUARD_MESSAGE )]] IMGUI_API bool MenuItemEx( const utf8* label, const utf8* icon, const utf8* shortcut, bool selected, bool enabled );

    // 트리 노드 · 접는 머리 · 하위 메뉴는 열렸을 때만 짝(`TreePop` · `EndMenu`)을 부른다. 짝을 범위 형식이 부르는 `EditorWidgets::drawTreeNode` · `beginMenu` 만 연다.
    #define SW_EDITOR_TREE_GUARD_MESSAGE "editor code does not call ImGui tree nodes, collapsing headers or menus directly - use EditorWidgets::drawTreeNode (EditorTreeNodeScope) / beginMenu / beginMainMenuBar (EditorMenuScope)"
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNode( const utf8* label );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNode( const utf8* str_id, const utf8* fmt, ... );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNode( const void* ptr_id, const utf8* fmt, ... );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeV( const utf8* str_id, const utf8* fmt, va_list args );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeV( const void* ptr_id, const utf8* fmt, va_list args );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeEx( const utf8* label, ImGuiTreeNodeFlags flags );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeEx( const utf8* str_id, ImGuiTreeNodeFlags flags, const utf8* fmt, ... );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeEx( const void* ptr_id, ImGuiTreeNodeFlags flags, const utf8* fmt, ... );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeExV( const utf8* str_id, ImGuiTreeNodeFlags flags, const utf8* fmt, va_list args );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeExV( const void* ptr_id, ImGuiTreeNodeFlags flags, const utf8* fmt, va_list args );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API void TreePush( const utf8* str_id );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API void TreePush( const void* ptr_id );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API void TreePop();
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool CollapsingHeader( const utf8* label, ImGuiTreeNodeFlags flags );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool CollapsingHeader( const utf8* label, bool* p_visible, ImGuiTreeNodeFlags flags );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool BeginMenu( const utf8* label, bool enabled );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API void EndMenu();
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool BeginMainMenuBar(); // `EditorWidgets::beginMainMenuBar`
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API void EndMainMenuBar();
    // imgui_internal.h 의 트리 · 메뉴 겹
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool TreeNodeBehavior( ImGuiID id, ImGuiTreeNodeFlags flags, const utf8* label, const utf8* label_end );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API void TreePushOverrideID( ImGuiID id );
    [[deprecated( SW_EDITOR_TREE_GUARD_MESSAGE )]] IMGUI_API bool BeginMenuEx( const utf8* label, const utf8* icon, bool enabled );

    // 탭 막대 · 탭도 열렸을 때만 짝을 부른다. 짝을 범위 형식이 부르는 `EditorWidgets::beginTabBar` · `beginTabItem` 만 연다.
    #define SW_EDITOR_TAB_GUARD_MESSAGE "editor code does not call ImGui tab bars or tab items directly - use EditorWidgets::beginTabBar / beginTabItem (EditorTabScope)"
    [[deprecated( SW_EDITOR_TAB_GUARD_MESSAGE )]] IMGUI_API bool BeginTabBar( const utf8* str_id, ImGuiTabBarFlags flags );
    [[deprecated( SW_EDITOR_TAB_GUARD_MESSAGE )]] IMGUI_API void EndTabBar();
    [[deprecated( SW_EDITOR_TAB_GUARD_MESSAGE )]] IMGUI_API bool BeginTabItem( const utf8* label, bool* p_open, ImGuiTabItemFlags flags );
    [[deprecated( SW_EDITOR_TAB_GUARD_MESSAGE )]] IMGUI_API void EndTabItem();

    // 스타일 색 · 값 — Pop 개수를 손으로 세면 넣은 수와 어긋나 단언으로 멈추거나 다른 위젯 색이 샜다. 개수를 범위가 드는 `EditorStyleScope` 만 연다.
    #define SW_EDITOR_STYLE_GUARD_MESSAGE "editor code does not push or pop ImGui style colors, vars, fonts, text wrap or item widths directly - use EditorStyleScope{ { ImGuiCol_X, color }, ... } / EditorStyleScope( EditorFontSetup::getMonoFont() ) / EditorStyleScope( EditorStyleTextWrap{ x } ) (split begin/end: EditorStyleScope::pushDetached / popDetached)"
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushStyleColor( ImGuiCol index, ImU32 col );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushStyleColor( ImGuiCol index, const ImVec4& col );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PopStyleColor( int count );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushStyleVar( ImGuiStyleVar index, float value );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushStyleVar( ImGuiStyleVar index, const ImVec2& value );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushStyleVarX( ImGuiStyleVar index, float value_x );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushStyleVarY( ImGuiStyleVar index, float value_y );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PopStyleVar( int count );

    // 자식 창 — `BeginChild` 의 반환값과 상관없이 `EndChild` 를 불러야 한다. 짝을 범위 형식이 부르는 `EditorWidgets::beginChild` · `EditorChrome::beginSection`(`EditorChildScope`)만 연다.
    #define SW_EDITOR_CHILD_GUARD_MESSAGE "editor code does not call ImGui child windows directly - use EditorWidgets::beginChild / EditorChrome::beginSection (EditorChildScope ends the child)"
    [[deprecated( SW_EDITOR_CHILD_GUARD_MESSAGE )]] IMGUI_API bool BeginChild( const utf8* str_id, const ImVec2& size, ImGuiChildFlags child_flags, ImGuiWindowFlags window_flags );
    [[deprecated( SW_EDITOR_CHILD_GUARD_MESSAGE )]] IMGUI_API bool BeginChild( ImGuiID id, const ImVec2& size, ImGuiChildFlags child_flags, ImGuiWindowFlags window_flags );
    [[deprecated( SW_EDITOR_CHILD_GUARD_MESSAGE )]] IMGUI_API void EndChild();
    // imgui_internal.h 의 자식 창 겹
    [[deprecated( SW_EDITOR_CHILD_GUARD_MESSAGE )]] IMGUI_API bool BeginChildEx( const utf8* name, ImGuiID id, const ImVec2& size_argument, ImGuiChildFlags child_flags, ImGuiWindowFlags window_flags );

    // id 스택 — 손으로 짝을 맞추면 이른 return · continue 길에서 `PopID` 가 빠졌다. 같은 인자를 받는 범위 형식 `EditorIDScope` 만 연다.
    #define SW_EDITOR_ID_GUARD_MESSAGE "editor code does not push or pop the ImGui id stack directly - use EditorIDScope( id ) (same arguments as PushID)"
    [[deprecated( SW_EDITOR_ID_GUARD_MESSAGE )]] IMGUI_API void PushID( const utf8* str_id );
    [[deprecated( SW_EDITOR_ID_GUARD_MESSAGE )]] IMGUI_API void PushID( const utf8* str_id_begin, const utf8* str_id_end );
    [[deprecated( SW_EDITOR_ID_GUARD_MESSAGE )]] IMGUI_API void PushID( const void* ptr_id );
    [[deprecated( SW_EDITOR_ID_GUARD_MESSAGE )]] IMGUI_API void PushID( int int_id );
    [[deprecated( SW_EDITOR_ID_GUARD_MESSAGE )]] IMGUI_API void PopID();
    // imgui_internal.h 의 id 겹
    [[deprecated( SW_EDITOR_ID_GUARD_MESSAGE )]] IMGUI_API void PushOverrideID( ImGuiID id );

    // 묶음 · 막힘 — 짝을 손으로 맞추면 이른 return 길에서 `EndDisabled` · `EndGroup` 이 빠졌다. 짝을 범위가 부르는 `EditorChrome::beginGroup` · `beginDisabled`(`EditorChromeScope`)만 연다.
    #define SW_EDITOR_LAYOUT_GUARD_MESSAGE "editor code does not call ImGui groups, disabled blocks or indents directly - use EditorChrome::beginGroup / beginDisabled / beginIndent (EditorChromeScope ends the block)"
    [[deprecated( SW_EDITOR_LAYOUT_GUARD_MESSAGE )]] IMGUI_API void BeginGroup();
    [[deprecated( SW_EDITOR_LAYOUT_GUARD_MESSAGE )]] IMGUI_API void EndGroup();
    [[deprecated( SW_EDITOR_LAYOUT_GUARD_MESSAGE )]] IMGUI_API void BeginDisabled( bool disabled );
    [[deprecated( SW_EDITOR_LAYOUT_GUARD_MESSAGE )]] IMGUI_API void EndDisabled();
    // 들여쓰기도 같은 짝이다 — `EditorChrome::beginIndent`(범위가 같은 폭으로 되돌린다)만 연다.
    [[deprecated( SW_EDITOR_LAYOUT_GUARD_MESSAGE )]] IMGUI_API void Indent( float indent_w );
    [[deprecated( SW_EDITOR_LAYOUT_GUARD_MESSAGE )]] IMGUI_API void Unindent( float indent_w );

    // 글꼴 · 줄바꿈 폭 · 항목 폭 스택 — 스타일 색 · 값과 같은 짝이다. `EditorStyleScope`(`EditorStyleFont` · `EditorStyleTextWrap`)만 연다. 다음 항목 하나의 폭은 `SetNextItemWidth`.
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushFont( ImFont* font, float font_size_base_unscaled );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PopFont();
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushTextWrapPos( float wrap_local_position_x );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PopTextWrapPos();
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushItemWidth( float item_width );
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PopItemWidth();
    // imgui_internal.h 의 여러 칸 폭 넣기 — 칸마다 `PopItemWidth` 로 빼는 짝이다. 어댑터(`EditorWidgets::drawVector3Control`)만 쓴다.
    [[deprecated( SW_EDITOR_STYLE_GUARD_MESSAGE )]] IMGUI_API void PushMultiItemsWidths( int components, float width_full );
} // namespace ImGui

#endif // defined( IMGUI_VERSION ) && SW_EDITOR_WIDGET_ADAPTER == 0
