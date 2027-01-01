#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/StructRows.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Panels/Asset/UIPreview/Model/UIPreviewViewModel.h"
#include "Editor/Shell/Backend/ImGuiRenderer.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetNavigation.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>

namespace sw
{
    namespace
    {
        constexpr float32 kMinPreviewTimeline = 0.001f; ///< 0 으로 나누지 않게 하는 재생 길이의 아래 끝(초)
    } // namespace

    struct PropertyInfo;

    class IRHIDevice;
    class UIScreen;
    class UISubsystem;
    class Widget;
} // namespace sw

namespace sw::editor
{
    /**
     * @class UIPreviewPanel
     * @brief UI 문서를 게임 UI 와 따로 오프스크린 화면(`UIOffscreenScreensSubsystem::open` — 렌더 텍스처 대상 캔버스)으로 지어 ImGui 이미지로 봅니다
     *        (유니티 UI Builder · UMG 디자이너의 미리보기에 해당합니다).
     * @details 해상도 견본은 게임과 같은 배율 규칙(`UISubsystem::getScaleSettings`)으로 뷰포트를 만들고, UI 배율 · 글자 배율 · 안전 영역 · 테마 · 언어는 이 미리보기에만 겁니다.
     *          언어는 문화권이 전역이라 게임 UI 를 건드리지 않도록 관리자 사본(`LocalizationSubsystem::copyStateFrom`)을 모델이 소유하고 화면에 겁니다(`qps-ploc`, `qps-plocm` 포함).
     *          문서를 고치면 핫 리로드가 미리보기도 다시 만듭니다. 레이아웃 사각형 · 고른 위젯은 ImGui 그리기 목록으로 이미지 위에 추가합니다(캔버스를 바꾸지 않는다).
     *
     *          고른 위젯의 프로퍼티는 `EditorPropertyGrid` 로 고치고, 고칠 때마다 되돌리기 항목이 하나 쌓입니다(`UndoRecorder::push`). Ctrl+S 나 Save 는 `UIDocumentWriter` 로
     *          문서를 다시 씁니다 — 파일 감시가 미리보기를 다시 만든다. 입력 흉내(마우스 호버 · 클릭 · 탐색 방향)와 애니메이션 재생은 미리보기 트리의 값을 바꾸므로, 그 뒤에는
     *          Reload 로 문서 값을 되찾을 때까지 저장을 막는다(바뀐 슬라이더 값 · 애니메이션 중간 값이 문서에 쓰이지 않게 한다).
     *
     *          디자이너(유니티 UI Builder 의 Library · UMG 의 Palette 와 Canvas 슬롯 손잡이): 팔레트는 만들 수 있는 모든 `Widget` 타입이고, 항목을 트리 줄이나 이미지에 끌어 놓거나
     *          Add 로 고른 위젯에 붙인다(패널이면 그 안, 아니면 그 뒤). Delete 는 고른 위젯과 그 자식을 지우며 Undo 가 같은 위젯을 같은 위치에 되돌린다. 부모가 캔버스 패널인
     *          위젯에는 슬롯 손잡이(가운데 옮기기 · 네 변)가 떠서 끌면 `_slot` 의 오프셋이 바뀐다. 구조를 고치면 문서 순서 번호가 밀리므로 되돌리기 항목은 부모의 번호와 자식 번호로 위치를 가리키고,
     *          지운 위젯은 되돌리기 항목이 쥔다. 구조 편집은 입력 흉내 · 애니메이션과 달리 문서를 바꾸는 편집이라 저장을 막지 않는다.
     *          판단(뷰포트 · 맞춤 · 점 옮기기 · 트리 줄 · 언어 목록 · 속성 텍스트 · 끼우기 · 분리하기 · 슬롯 끌기)은 `UIPreviewLogic`(ImGui 없음 — EditorTest).
     *          여는 길은 문서 기반(`EditorDocumentPanel`, UIDocument 종류)이다 — 경로 칸 · 콘텐츠 브라우저 · Quick Open · `asset.openScratch` 가 모두 에셋 포커스로 열고,
     *          미저장 편집이 있으면 바꾸기 전에 묻는다. 예전에는 포커스 확인을 모델이 따로 들고(`syncWorkspaceFocusKey`) 다른 문서를 열면 편집을 경고만 남기고 버렸다.
     *          상태 · 명령(문서 · 화면 · 보기 설정 · 고름 · 입력 흉내 · 애니메이션 · 되돌리기 · 저장)은 모델(`UIPreviewViewModel`, ImGui 없음)이 갖고, 이 패널은 ImGui 로 그리고
     *          입력을 모델 명령으로 옮기며 ImGui 텍스처 등록만 직접 든다(뷰).
     */
    class UIPreviewPanel : public EditorDocumentPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize          = EditorTextExtent::ofText( 147.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kLeftColumns          = 45.0f;
        static constexpr float32          kLanguageComboColumns = 20.0f; ///< 언어 콤보 폭(글자 칸) — 줄바꿈 판단과 폭이 같은 값을 쓴다
        static constexpr float32          kIndentPerLevel       = 12.0f;
        static constexpr float32          kTreeRatio            = 0.28f; ///< 왼쪽 영역에서 위젯 트리가 차지하는 높이 비율
        static constexpr float32          kPaletteRatio         = 0.22f; ///< 팔레트가 차지하는 높이 비율(나머지는 인스펙터)
        static constexpr EditorPx         kHandleSize{ 9.0f };           ///< 슬롯 손잡이 한 변(96 DPI 픽셀)
        static constexpr float32          kLayoutColorAlpha       = 0.45f;
        static constexpr float32          kSafeZoneColorAlpha     = 0.8f;
        static constexpr float32          kResolutionComboColumns = 25.0f; ///< 글자 칸 수
        static constexpr float32          kThemeComboColumns      = 20.0f;
        static constexpr float32          kScaleSliderColumns     = 19.0f;
        static constexpr float32          kAnimationComboColumns  = 16.0f;
        static constexpr float32          kTimelineColumns        = 29.0f;
        static constexpr float32          kMinTextScale           = 0.75f;
        static constexpr float32          kMaxSafeZone            = 0.1f; ///< 화면 변 대비 안전 영역의 위 끝
        static constexpr float32          kMaxFillWeight          = 1000.0f;
        static constexpr float32          kMaxSlotSize            = 100000.0f; ///< 크기 칸의 위 끝(UI 단위)
        static constexpr float32          kMinIndent              = 0.001f;    ///< 깊이 0 에서도 들여쓰기 폭이 0 이 아니게 한다(0 은 스타일 기본 폭을 뜻한다)

        /** @brief 레이아웃 사각형 · 안전 영역 선의 색입니다(테마 토큰 — 정보색 · 오류색을 반투명으로). */
        static Color getLayoutColor() { return SW_THEME_COLOR( "Signal", "Info" ).withAlpha( kLayoutColorAlpha ); }
        static Color getSafeZoneColor() { return SW_THEME_COLOR( "Signal", "Error" ).withAlpha( kSafeZoneColorAlpha ); }

        /** @brief 팔레트 위젯 타입 끌기가 진행 중이면 그 타입 이름을 @p outTypeName 에 담고 true 입니다(놓을 자리를 열지 않는다 — R11 의 거르기 입구). */
        static bool peekPaletteType( string& outTypeName )
        {
            EditorDragPayload payload{};
            return EditorInputGUI::peekPayload( EditorPayloadTypeSet{ EditorPayloadType::WidgetType }, payload ) &&
                   EditorDragPayload::tryGetName( EditorPayloadType::WidgetType, payload._id, outTypeName );
        }

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "ui_preview";

        UIPreviewPanel();
        ~UIPreviewPanel() override;

        /** @brief 미리보기 화면을 닫고 ImGui 텍스처를 놓습니다. */
        void shutdown() override;

        /** @brief 마지막으로 그린 프레임의 값입니다(자동화 감시 값). */
        const UIPreviewViewModel::WatchValues& getWatchValues() const { return _model.getWatchValues(); }
        /** @brief 문서를 그린 프레임의 감시 값 묶음입니다. 문서가 없으면 nullptr 입니다. */
        const UIPreviewViewModel::WatchValues* findWatchValues() const { return getWatchValues()._bValid ? &getWatchValues() : nullptr; }
        /** @brief `findWatchValues` 와 같되 고른 위젯이 없어도 nullptr 입니다(고른 위젯의 칸을 읽는 감시 값). */
        const UIPreviewViewModel::WatchValues* findSelectedWatchValues() const { return getWatchValues()._bValid && getWatchValues()._bSelectedValid ? &getWatchValues() : nullptr; }

    protected:
        /** @brief 고친 문서를 `UIDocumentWriter` 로 파일에 씁니다. 입력 흉내나 애니메이션으로 트리 값이 바뀐 상태면 `canSaveDocument` 가 막습니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 문서를 읽었고(기반) 미리보기 트리가 문서 값 그대로일 때만(모델) 저장합니다. */
        [[nodiscard]] bool canSaveDocument() const override;
        /** @brief 문서 기반의 구간에 더해, 활성 위젯이 풀렸으면 모델이 쥔 프로퍼티 편집 구간을 되돌리기 항목 하나로 맺습니다(감사 P0-1). */
        void flushDocumentInteraction() override;
        void drawDocumentContent() override;

    private:
        /** @brief Slot 필드 한 번 그리기의 상태(슬롯 사본 · 필터 · 직전 컨트롤을 그렸는지)와 컨트롤 그룹별 그리기입니다. */
        struct SlotFieldPass;

        /** @brief 모델이 문서 dirty 를 바꿀 때 부릅니다(패널의 dirty 가 원본 하나다). */
        void setDocumentDirty( bool bDirty );
        /** @brief 렌더 텍스처를 ImGui 텍스처로 등록합니다(핸들이 바뀌면 다시). */
        void releaseTexture() { _image.release(); }
        void drawToolbar();
        void drawLanguageCombo();
        void drawInteractionBar( UIScreen& screen );
        void drawAnimationBar( UIScreen& screen );
        void drawWidgetList( UIScreen& screen );
        void drawInspector( UIScreen& screen );
        void drawImage( UIScreen& screen );
        /** @brief 이번 프레임의 에디터 포인터를 UI 단위로 옮겨 모델의 입력 흉내에 넣습니다. */
        void feedPointer( UIScreen& screen, const float2& drawSize, const float2& origin, bool bHovered );
        // --- 디자이너: 팔레트 · 끌어 놓기 · 슬롯 손잡이 ---------------------------------------------------------------
        /** @brief 팔레트(위젯 타입 목록)를 그립니다. 항목을 끌어 트리 줄이나 이미지에 놓거나, 고른 뒤 Add 로 고른 위젯에 붙입니다. */
        void drawPalette( UIScreen& screen );
        /** @brief @p pTarget(트리 줄 · 이미지 위 점 아래 위젯)에 팔레트 항목을 놓을 수 있게 합니다(바로 앞에 그린 항목이 놓는 위치). @p draggedType 은 `peekPaletteType` 이 담은 끄는 중인 타입입니다. */
        void acceptPaletteDrop( UIScreen& screen, const string& draggedType, Widget* pTarget );
        /** @brief 선택한 위젯의 슬롯 손잡이를 이미지 위에 그리고 끄는 대로 슬롯을 고칩니다(부모가 캔버스 패널일 때). */
        void drawSlotHandles( UIScreen& screen, const float2& drawSize, const float2& origin );
        /**
         * @brief 부모가 상자 · 격자 패널인 선택 위젯에 옮기기 손잡이 하나를 그립니다. 끌어 놓은 점으로 상자는 자식 순서를, 격자는 행 · 열을 바꿉니다.
         * @details 끄는 동안은 놓일 위치만 표시하고 트리를 바꾸지 않는다 — 놓을 때 한 번 바꾸고 되돌리기 항목 하나를 남긴다(상자는 `reorderChild`, 격자는 `commitSlotEdit`).
         */
        void drawLayoutHandle( UIScreen& screen, const float2& drawSize, const float2& origin );
        /**
         * @brief 인스펙터 위에 고른 위젯의 Slot 필드를 그립니다 — 부모 패널이 읽는 필드만(`UIPreviewLogic::findSlotProperties`) 보입니다(상자 · 겹침 · 격자 · 흐름 · 캔버스 …).
         * @details 되돌리기는 슬롯 손잡이와 같다 — 끄는 동안은 슬롯을 바로 고치고, 손을 놓으면 `_slot` 텍스트 전후 한 쌍을 `commitSlotEdit` 로 남긴다.
         */
        void drawSlotSection( Widget& widget );
        /** @brief 방금 그린 Slot 필드 컨트롤 하나의 편집을 맺습니다. @p frameText 는 그 컨트롤을 그리기 전 `_slot` 텍스트, @p bImmediate 는 콤보 · 체크처럼 한 번에 끝나는 편집입니다. */
        void finishSlotField( Widget& widget, const PropertyInfo& slotProp, const string& frameText, bool bChanged, bool bImmediate );

    private:
        /** @brief 미리보기를 닫습니다. 다음 그리기의 `syncPreview` 가 열린 경로(이 읽기 뒤의 @p path)를 디스크에서 다시 짓는다. 고친 값은 버린다. */
        ReadResult loadDocument( string_view path ) override;
        /** @brief 문서 · 조각 · 시트는 워커가 캐시에 읽는다(`UIPreviewViewModel::prepareRead`). */
        bool prepareDocumentRead( string_view path, EditorDocumentPreparedRead& /*outPrepared*/ ) override { return _model.prepareRead( path ); }

    private:
        /** @brief 처음 여는 문서입니다(`UIPreviewViewModel::getDefaultDocument`). */
        string getDefaultDocumentPath() const override;

    private:
        UIPreviewViewModel                     _model;               ///< 상태와 명령(ImGui 없음)
        EditorPropertyGrid                     _grid;                ///< 고른 위젯의 프로퍼티 그리드
        vector<uint32>                         _listTreeRow;         ///< 위젯 목록에 보이는 줄 번호(그릴 때마다 채운다)
        vector<UIRect>                         _listLayoutRect;      ///< 레이아웃 사각형(그릴 때마다 채운다)
        string                                 _slotDragBaseline;    ///< 슬롯 손잡이를 끌기 시작할 때의 `_slot` 텍스트
        string                                 _slotFieldBaseline;   ///< Slot 필드 컨트롤을 끌기 시작할 때의 `_slot` 텍스트
        EditorViewImageRegistration            _image;               ///< 미리보기 화면의 ImGui 등록(이 패널 소유)
        optional<uint32>                       _slotDragOrdinal;     ///< 슬롯 손잡이를 끄는 위젯의 문서 순서 번호(고른 위젯이 없으면 비어 있다)
        EditorTimelineState                    _animationTimeline;   ///< 애니메이션 시간 막대(`EditorTimeline` 눈금자)의 입력 칸 상태
        fixed_string<constant::buffer::kMax64> _paletteFilter;       ///< 팔레트 검색어
        fixed_string<constant::buffer::kMax64> _treeFilter;          ///< 위젯 목록 검색어
        uint8                                  _bShowLayout;         ///< 레이아웃 사각형을 겹쳐 그린다
        uint8                                  _bSlotDragging   : 1; ///< 슬롯 손잡이를 끄는 중인지
        uint8                                  _bLayoutDragging : 1; ///< 상자 · 격자 옮기기 손잡이를 끄는 중인지
    };

    SW_EDITOR_PANEL( UIPreviewPanel, "UI Preview", "Shows a UI document at the screen sizes you pick and edits its widgets", EditorPanelCategory::SpriteUI, 120, SW_EDITOR_ICON_NAME( "Widget" ) );

    // 열린 패널이 문서를 그린 프레임의 값이다(`findWatchValues`). 고른 위젯의 칸은 고른 것이 없으면 값이 없다(`findSelectedWatchValues`).
    SW_AUTOMATION_WATCH( editorUIPreviewWidgetCount, "Editor.UIPreviewWidgetCount", "Widgets in the UI Preview tree (no value while the panel is closed or has no document)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_widgetCount>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewFirstTextBytes, "Editor.UIPreviewFirstTextBytes",
                         "UTF-8 bytes of the displayed text of the first text widget in the UI Preview (longer in an expanding pseudo-language)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_firstTextBytes>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewRightToLeft, "Editor.UIPreviewRightToLeft", "1 when the UI Preview root lays out right to left (qps-plocm)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_bRightToLeft>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewHoveredOrdinal, "Editor.UIPreviewHoveredOrdinal", "Document-order index of the widget under the simulated pointer in the UI Preview, -1 when none",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_hoveredOrdinal>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewHoveredFocusable, "Editor.UIPreviewHoveredFocusable", "1 when the widget under the simulated pointer can take focus (a button)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_bHoveredFocusable>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewFocusedOrdinal, "Editor.UIPreviewFocusedOrdinal", "Document-order index of the focused widget in the UI Preview (set by the navigation buttons), -1 when none",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_focusedOrdinal>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSelectedOpacity, "Editor.UIPreviewSelectedOpacity", "Opacity of the widget selected in the UI Preview (no value without a selection)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findSelectedWatchValues, &UIPreviewViewModel::WatchValues::_selectedOpacity>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewDirty, "Editor.UIPreviewDirty", "1 when the UI Preview has edits not yet written to the document",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_bDirty>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewAnimationTime, "Editor.UIPreviewAnimationTime", "Playback time (seconds) of the animation chosen in the UI Preview, 0 when it is not playing",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_animationTime>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewAnimationPlaying, "Editor.UIPreviewAnimationPlaying", "1 while the animation chosen in the UI Preview is playing (a paused one counts as stopped)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_bAnimationPlaying>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewTextureReady, "Editor.UIPreviewTextureReady", "1 once the UI Preview render texture is registered with ImGui and the picture is drawn",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_bTextureReady>), Render );
    // 활동 수 없음: 저장한 파일의 OS 파일 감시 알림 하나를 기다린다 — 알림 앞에 셀 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorUIPreviewReloadedAfterSave, "Editor.UIPreviewReloadedAfterSave",
                              "1 once the UI Preview rebuilt its tree from the file after the last Save (proves the write reached the document)",
                              (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_bReloadedAfterSave>), nullptr, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSlotEditable, "Editor.UIPreviewSlotEditable",
                         "1 when the selected widget's slot can be dragged by handles (its parent is a canvas panel); no value without a selection",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findSelectedWatchValues, &UIPreviewViewModel::WatchValues::_bSlotEditable>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSelectedOffsetMinX, "Editor.UIPreviewSelectedOffsetMinX", "Slot _offsetMin._x of the selected widget (a handle drag changes it)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findSelectedWatchValues, &UIPreviewViewModel::WatchValues::_selectedOffsetMinX>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewPaletteCount, "Editor.UIPreviewPaletteCount", "Widget types the UI Preview palette lists (every constructible Widget subclass)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_paletteCount>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSlotEditCount, "Editor.UIPreviewSlotEditCount",
                         "Slot edits applied in the UI Preview (canvas handles, Slot fields, box order and grid cell handles; one undo entry each)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_slotEditCount>), Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewLanguageIndex, "Editor.UIPreviewLanguageIndex", "Row of the UI Preview language combo (0 = the game language)",
                         (&EditorPanelWatch::readField<&UIPreviewPanel::findWatchValues, &UIPreviewViewModel::WatchValues::_languageIndex>), Simulation );

    UIPreviewPanel::UIPreviewPanel()
        : EditorDocumentPanel( EditorAssetType{ UIDocumentAsset::kAssetType }, EditorDocumentLoadPolicy::OnOpen, kInitialSize ) // 열면 포커스가 없어도 처음 문서(에디터 도구 기본값)를 짓는다
        , _model{ getDocumentCommandStack() }                                                                                   // 기반이 먼저 섰다 — 문서의 스택이 있다
        , _grid{}
        , _listTreeRow{}
        , _listLayoutRect{}
        , _slotDragBaseline{}
        , _slotFieldBaseline{}
        , _image{ EditorViewImageUse::Canvas }
        , _slotDragOrdinal{}
        , _animationTimeline{}
        , _paletteFilter{}
        , _treeFilter{}
        , _bShowLayout{ SW_TRUE }
        , _bSlotDragging{ SW_FALSE }
        , _bLayoutDragging{ SW_FALSE }
    {
        _model.setDirtyListener( SW_DELEGATE_METHOD( Delegate<void( bool )>, &UIPreviewPanel::setDocumentDirty, this ) );
        _model.setTargetReleaseListener( SW_DELEGATE_METHOD( Delegate<void()>, &UIPreviewPanel::releaseTexture, this ) );
    }

    UIPreviewPanel::~UIPreviewPanel() = default;

    void UIPreviewPanel::setDocumentDirty( bool bDirty )
    {
        if ( bDirty )
        {
            markDocumentDirty();
        }
        else
        {
            clearDocumentDirty();
            // 모델이 디스크 문서로 다시 짓기 앞(`closePreview`)이거나 핫 리로드가 다시 지은 뒤다. 핫 리로드가 읽은 뒤의 바깥 쓰기는 감시가 다시 알려 트리를 또 짓고 여기로 다시 온다.
            vector<DiskPath> listPath;
            collectFilesToSave( listPath );
            for ( const DiskPath& path : listPath )
            {
                getAssetWriter().acceptRead( AssetReadBaseline{ path } );
            }
        }
    }

    void UIPreviewPanel::shutdown()
    {
        releaseTexture();
        _model.shutdown();
    }

    bool UIPreviewPanel::canSaveDocument() const
    {
        return EditorDocumentPanel::canSaveDocument() && _model.canSaveDocument();
    }

    bool UIPreviewPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer );
    }

    ReadResult UIPreviewPanel::loadDocument( string_view /*path*/ )
    {
        // 짓기는 다음 그리기의 `syncPreview` 가 한다 — 짓지 못하면 미리보기가 오류를 보이고 저장은 모델이 막는다(`UIPreviewViewModel::canSaveDocument`).
        _model.openDocument();
        return ReadResult::Read;
    }

    string UIPreviewPanel::getDefaultDocumentPath() const
    {
        return UIPreviewViewModel::getDefaultDocument().get();
    }

    void UIPreviewPanel::flushDocumentInteraction()
    {
        EditorDocumentPanel::flushDocumentInteraction();
        if ( EditorWidgets::getEditInteraction() == EditInteraction::Commit )
            _model.finishPropertyInteraction(); // 그리드 끌기 · 글 칸이 풀린 프레임이다 — 구간 하나가 되돌리기 항목 하나다
    }

    void UIPreviewPanel::drawLanguageCombo()
    {
        const string& language = _model.getLanguage();
        const string  preview  = language.empty() ? string( SW_LOCKEY( "EditorUIPreview", "GameLanguage" ) ) : language;
        EditorChrome::setNextItemWidthColumns( kLanguageComboColumns );
        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##uipreviewlang", preview.c_str() );
        EditorAutomationTags::record( "uipreview.language" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PreviewLanguage" ) );
        if ( combo.isOpen() == false )
            return;
        const vector<string>& listLanguage = _model.getLanguageChoices();
        for ( uint32 index = 0; index < listLanguage.size(); ++index )
        {
            const string& code  = listLanguage[index];
            string        label = code.empty() ? string( SW_LOCKEY( "EditorUIPreview", "GameLanguage" ) ) : code;
            if ( UIPreviewLogic::isPseudoLanguage( code ) )
                label = SW_LOCKEYFORMAT( "EditorUIPreview", "PseudoLanguage", TextArgumentList().addText( "code", code ) );
            if ( EditorWidgets::drawSelectable( { label.c_str(), code == language } ) )
                _model.selectLanguage( index );
            EditorAutomationTags::recordFormat( "uipreview.language.%#", code.empty() ? "game" : code.c_str() );
        }
    }

    void UIPreviewPanel::drawToolbar()
    {
        // 문서 고르기는 문서 패널의 열기 줄이다. 고른 문서는 포커스로 넘어가 미저장 확인을 거친 뒤 읽히고, 열린 경로는 기반 하나가 든다.
        drawDocumentOpenBar( "uipreview" );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "uipreview", SW_LOCKEY( "EditorUIPreview", "ReloadTip" ) );
        const bool bCanSave = canSaveDocument() && isDocumentDirty();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanSave == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "uipreview", SW_LOCKEY( "EdTip", "PreviewWriteBack" ) );
        }
        // 도구 줄이 패널보다 길면 오른쪽 콤보(언어)가 패널 밖에 놓여 누를 수 없다 — 들어가지 않으면 줄을 바꾼다.
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kResolutionComboColumns ) );
        EditorChrome::setNextItemWidthColumns( kResolutionComboColumns );
        const UIResolutionPreset* pSelectedResolution = _model.loadSelectedResolution();
        {
            const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##uipreviewres", pSelectedResolution != nullptr ? pSelectedResolution->_name.c_str() : "-" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "ResolutionTip" ) );
            if ( combo.isOpen() )
            {
                const vector<UIResolutionPreset>& listResolution = _model.getResolutionTable()._listResolution;
                for ( uint32 index = 0; index < static_cast<uint32>( listResolution.size() ); ++index )
                {
                    if ( EditorWidgets::drawSelectable( { listResolution[index]._name.c_str(), index == _model.getResolutionIndex() } ) )
                        _model.setResolutionIndex( index );
                }
            }
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kThemeComboColumns ) );
        EditorChrome::setNextItemWidthColumns( kThemeComboColumns );
        const hashed_string& chosenTheme = _model.getTheme();
        {
            const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##uipreviewtheme", chosenTheme.empty() ? SW_LOCKEY( "EditorUIPreview", "GameTheme" ) : chosenTheme.c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "ThemeTip" ) );
            if ( combo.isOpen() )
            {
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorUIPreview", "GameTheme" ), chosenTheme.empty() } ) )
                    _model.setTheme( hashed_string{} );
                vector<hashed_string> listThemeName; // 콤보를 연 동안만 모은다
                UIPreviewViewModel::collectThemeNames( listThemeName );
                for ( const hashed_string& themeName : listThemeName )
                {
                    if ( EditorWidgets::drawSelectable( { themeName.c_str(), themeName == chosenTheme } ) )
                        _model.setTheme( themeName );
                }
            }
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kLanguageComboColumns ) );
        drawLanguageCombo();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "UIScale" ) );
        EditorChrome::setNextItemWidthColumns( kScaleSliderColumns );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##UIscale" ), &_model.editUIScale(), 0.5f, 2.0f, "%.2f" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "UIScaleTip" ) );
        ImGui::SameLine();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "TextScale" ) );
        EditorChrome::setNextItemWidthColumns( kScaleSliderColumns );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Textscale" ), &_model.editTextScale(), kMinTextScale, 2.0f, "%.2f" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "TextScaleTip" ) );
        ImGui::SameLine();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "SafeZone" ) );
        EditorChrome::setNextItemWidthColumns( kScaleSliderColumns );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Safezone" ), &_model.editSafeZone(), 0.0f, kMaxSafeZone, "%.3f" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "SafeZoneTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Rotate" ) ) );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Rotate" ) }, _model.getMutableRotated() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "RotateTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "LayoutRects" ) ) );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "LayoutRects" ) }, _bShowLayout );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "LayoutRectsTip" ) );
    }

    void UIPreviewPanel::drawInteractionBar( UIScreen& screen )
    {
        bool bInteract = _model.isInteracting();
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Interact" ), &bInteract } ) )
            _model.setInteracting( bInteract );
        EditorAutomationTags::record( "uipreview.interact" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PreviewSimulatePointer" ) );
        ImGui::SameLine();
        // 탐색 방향(키보드, 패드의 방향 입력) 흉내 — 포커스를 옮기고 포커스 테두리(`:focus-visible`)를 보인다.
        struct NavigationButton
        {
            const utf8*           _pMark;
            ImGuiDir              _dir;
            UINavigationDirection _direction;
        };
        static constexpr NavigationButton kArrNavigation[] = {
            {   "up",    ImGuiDir_Up,    UINavigationDirection::Up},
            { "down",  ImGuiDir_Down,  UINavigationDirection::Down},
            { "left",  ImGuiDir_Left,  UINavigationDirection::Left},
            {"right", ImGuiDir_Right, UINavigationDirection::Right},
        };
        for ( const NavigationButton& button : kArrNavigation )
        {
            StringBuilder<constant::buffer::kMax32> id;
            id.appendFormat( "##uipreviewnav%#", button._pMark );
            if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::arrow( id.c_str(), button._dir ) ) )
                (void)_model.navigateFocus( screen, static_cast<uint32>( button._direction ) );
            EditorAutomationTags::recordFormat( "uipreview.nav.%#", button._pMark );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "MoveThePreviewFocusInThisDirection" ) );
            ImGui::SameLine();
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Accept" ) } ) )
            _model.acceptFocus( screen );
        EditorAutomationTags::record( "uipreview.nav.accept" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PressTheFocusedWidgetUIAcceptIts" ) );
    }

    void UIPreviewPanel::drawAnimationBar( UIScreen& screen )
    {
        UIAnimationPlayer&         player        = screen.getAnimationPlayer();
        const vector<UIAnimation>& listAnimation = UIPreviewLogic::getAnimations( player );
        if ( listAnimation.empty() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorUIPreview", "NoAnimations" ) );
            return;
        }
        const hashed_string chosen = _model.syncAnimation( player );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( kAnimationComboColumns );
        {
            const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##uipreviewanimation", chosen.c_str() );
            EditorAutomationTags::record( "uipreview.animation" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "DocumentAnimationToPreviewThePreviewNever" ) );
            if ( combo.isOpen() )
            {
                for ( const UIAnimation& animation : listAnimation )
                {
                    if ( EditorWidgets::drawSelectable( { animation._name.c_str(), animation._name == chosen } ) )
                        _model.chooseAnimation( player, animation._name );
                    EditorAutomationTags::recordFormat( "uipreview.animation.%#", animation._name.c_str() );
                }
            }
        }
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Play" ), SW_LOCKEY( "EdTip", "PlayTheChosenAnimationFromTheStart" ) ) ) )
            _model.playAnimation( player );
        EditorAutomationTags::record( "uipreview.animation.play" );
        const utf8* pPauseLabel = _model.isAnimationPaused() ? SW_LOCKEY( "EdText", "Resume" ) : SW_LOCKEY( "EdButton", "Pause" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _model.isAnimationActive( player ) == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( pPauseLabel, "uipreviewpause" ) } ) ) // 글이 Pause · Resume 으로 바뀌어도 같은 단추다
                _model.togglePauseAnimation( player );
        }
        EditorAutomationTags::record( "uipreview.animation.pause" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Stop" ) } ) )
            _model.stopAnimation( player );
        EditorAutomationTags::record( "uipreview.animation.stop" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Loop" ) ) );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Loop" ) }, _model.editAnimationLoop() );
        ImGui::SameLine();

        // 시간 막대 — 끌면 그 시각에서 멈춘 채 값을 보인다(이벤트는 보내지 않는다). 재생 중에는 지금 시각을 따라간다.
        float32    time{ 0.0f };
        float32    duration{ 0.0f };
        const bool bActive      = _model.readAnimationTime( player, time, duration );
        float32    scrubSeconds = time;
        {
            const float64  range = static_cast<float64>( MathUtil::max( duration, kMinPreviewTimeline ) );
            EditorTimeline ruler;
            ruler._pID          = "##uipreviewanimationtime";
            ruler._viewEnd      = range;
            ruler._rangeEnd     = range;
            ruler._time         = static_cast<float64>( time );
            ruler._pValueFormat = "%.2f";
            ruler._pMark        = "uipreview.animationtime";
            EditorChrome::setNextItemWidthColumns( kTimelineColumns );
            ruler._width                      = EditorWidth::measured( ImGui::CalcItemWidth() );
            const EditorTimelineResult result = ruler.drawRuler( _animationTimeline );
            if ( result._bTimeChanged != SW_FALSE )
            {
                scrubSeconds = static_cast<float32>( result._time );
                _model.scrubAnimation( player, scrubSeconds );
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", UIPreviewLogic::makeTimeLabel( bActive ? time : scrubSeconds, Duration::fromSeconds( duration ) ).c_str() );
    }

    void UIPreviewPanel::acceptPaletteDrop( UIScreen& screen, const string& draggedType, Widget* pTarget )
    {
        // 붙지 않을 자리는 놓을 자리를 열지 않는다(R11) — 놓은 뒤 경고로 버리지 않는다.
        if ( _model.canAddWidget( screen.getTree(), hashed_string( draggedType.c_str() ), pTarget ) == false )
            return;
        EditorInputGUI::DropResult drop{};
        if ( EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::WidgetType } }, drop ) )
            (void)_model.addWidget( screen, hashed_string( drop._name.c_str() ), pTarget ); // 위에서 거른 자리다
    }

    void UIPreviewPanel::drawPalette( UIScreen& screen )
    {
        _model.refreshPalette();
        Widget*    pSelected = screen.getTree().findWidgetByID( _model.getSelected() );
        const bool bCanAdd   = _model.getPaletteType().empty() == false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanAdd == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Add" ) } ) )
                (void)_model.addWidget( screen, _model.getPaletteType(), pSelected );
        }
        EditorAutomationTags::record( "uipreview.palette.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "AddTheChosenWidgetTypeIntoThe" ) );
        ImGui::SameLine();
        const bool bCanDelete = _model.canDeleteSelected( screen.getTree() );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanDelete == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Delete" ) } ) )
                (void)_model.deleteSelected( screen ); // 루트나 없는 선택은 못 지우고, 그때는 단추가 꺼져 있다
        }
        EditorAutomationTags::record( "uipreview.delete" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "RemoveTheSelectedWidgetAndItsChildren" ) );
        // 형제 사이 옮기기(UMG 계층 창의 위 · 아래 옮기기) — 끌기 손잡이가 없는 부모(겹침 · 캔버스)에서도 순서를 바꾼다.
        struct MoveButton
        {
            const utf8* _pMark;
            ImGuiDir    _dir;
            int32       _delta;
            const utf8* _pTip;
        };
        const MoveButton arrMove[] = {
            {  "moveup",   ImGuiDir_Up, -1, SW_LOCKEY( "EditorUIPreview", "MoveEarlierTip" )},
            {"movedown", ImGuiDir_Down,  1, SW_LOCKEY( "EditorUIPreview",   "MoveLaterTip" )},
        };
        for ( const MoveButton& button : arrMove )
        {
            ImGui::SameLine();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _model.canMoveSelected( screen.getTree(), button._delta ) == false );
                {
                    const ScopedEditorID idScope( button._pMark );
                    if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::arrow( "##uipreviewmove", button._dir ) ) )
                        _model.moveSelected( screen.getTree(), button._delta );
                }
            }
            EditorAutomationTags::recordFormat( "uipreview.%#", button._pMark );
            EditorWidgets::drawTooltip( button._pTip );
        }
        ImGui::SameLine();
        (void)EditorWidgets::drawSearchField( "##uipreviewpalettefilter", _paletteFilter, nullptr, EditorWidth::fill(), true, "uipreview.palette.filter" );

        const EditorListFilter  paletteFilter{ _paletteFilter.c_str() };
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##uipreviewpalettelist", EditorSize::inherit(), ImGuiChildFlags_None );
        uint32                  shownCount{ 0 };
        for ( const TypeInfo* pType : _model.getPaletteTypes() )
        {
            const utf8* pName = pType->_name.c_str();
            if ( paletteFilter.matches( pName ) == false )
                continue;
            ++shownCount;
            const bool bChosen = _model.getPaletteType() == pType->_name;
            if ( EditorWidgets::drawSelectable( { pName, bChosen, EditorSelectableFlags::AllowDoubleClick } ) )
            {
                _model.setPaletteType( pType->_name );
                if ( EditorInputGUI::wasItemDoubleClicked() )
                    (void)_model.addWidget( screen, _model.getPaletteType(), screen.getTree().findWidgetByID( _model.getSelected() ) );
            }
            EditorAutomationTags::recordFormat( "uipreview.palette.%#", pName );
            // 끌어서 트리 줄이나 이미지에 놓는다 — 놓는 쪽이 받는 패널을 고른다(`UIPreviewLogic::findDropContainer`). 페이로드는 {WidgetType, 타입 이름 id} 다.
            const EditorDragPayload payload{ EditorPayloadType::WidgetType, EditorDragPayload::registerName( EditorPayloadType::WidgetType, pName ) };
            EditorInputGUI::beginDragSource( { payload, pName } );
        }
        if ( shownCount == 0 && paletteFilter.isActive() )
            EditorWidgets::drawNoSearchResultHint( paletteFilter.getText() );
    }

    void UIPreviewPanel::drawSlotHandles( UIScreen& screen, const float2& drawSize, const float2& origin )
    {
        Widget*    pWidget         = screen.getTree().findWidgetByID( _model.getSelected() );
        const bool bCannotEditSlot = pWidget == nullptr || UIPreviewLogic::canEditSlotByHandle( *pWidget ) == false || drawSize._x <= 0.0f || drawSize._y <= 0.0f;
        if ( bCannotEditSlot )
            return;
        const PropertyInfo* pSlotProp = UIPreviewLogic::findWidgetProperty( *pWidget, Widget::getLayoutSlotPropertyName().get() );
        if ( pSlotProp == nullptr )
            return;
        const UIViewport& viewport = _model.getViewport();
        const UIRect      box      = UIPreviewLogic::mapUIToImage( pWidget->getGeometry().computeScreenBounds(), drawSize, viewport );
        const float32     half     = kHandleSize.toScreen() * 0.5f;
        for ( const UIPreviewSlotHandle& handle : StructRows<UIPreviewSlotHandles, UIPreviewSlotHandle>::view( kUIPreviewSlotHandles ) )
        {
            const utf8* const pName  = handle._pName;
            const float2      center = UIPreviewLogic::getSlotHandleCenter( handle, box );
            const ImVec2      corner{ origin._x + center._x - half, origin._y + center._y - half };
            ImGui::SetCursorScreenPos( corner );
            const ScopedEditorID idScope( pName );
            EditorWidgets::invisibleButton( "##handle", EditorSize::measured( half * 2.0f, half * 2.0f ) );
            EditorAutomationTags::recordFormat( "uipreview.handle.%#", pName );
            ImGui::GetWindowDrawList()->AddRectFilled( corner, ImVec2{ corner.x + half * 2.0f, corner.y + half * 2.0f }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ) );
            if ( ImGui::IsItemActivated() )
            {
                _bSlotDragging    = SW_TRUE;
                _slotDragOrdinal  = _model.getSelectedOrdinal();
                _slotDragBaseline = UIPreviewLogic::formatWidgetProperty( *pWidget, *pSlotProp );
            }
            if ( ImGui::IsItemActive() && _bSlotDragging )
            {
                // 마우스 이동량(화면 픽셀)을 UI 단위로 옮긴다 — 이미지가 뷰포트보다 작게 그려진다.
                WidgetLayoutSlot slot = pWidget->getLayoutSlot();
                if ( UIPreviewLogic::applySlotDrag( slot, handle, UIPreviewLogic::mapImageToUI( EditorInputGUI::getPointerState()._delta, drawSize, viewport ) ) )
                    pWidget->setLayoutSlot( slot );
            }
            if ( ImGui::IsItemDeactivated() && _bSlotDragging )
            {
                _bSlotDragging = SW_FALSE;
                (void)_model.commitSlotEdit( _slotDragOrdinal, _slotDragBaseline, UIPreviewLogic::formatWidgetProperty( *pWidget, *pSlotProp ) ); // 같으면 남기지 않는다
            }
        }
    }

    void UIPreviewPanel::drawLayoutHandle( UIScreen& screen, const float2& drawSize, const float2& origin )
    {
        WidgetTree& tree              = screen.getTree();
        Widget*     pWidget           = tree.findWidgetByID( _model.getSelected() );
        const bool  bCannotEditLayout = pWidget == nullptr || UIPreviewLogic::canEditLayoutByHandle( *pWidget ) == false || drawSize._x <= 0.0f || drawSize._y <= 0.0f;
        if ( bCannotEditLayout )
            return;
        const UIViewport& viewport = _model.getViewport();
        const UIRect      box      = UIPreviewLogic::mapUIToImage( pWidget->getGeometry().computeScreenBounds(), drawSize, viewport );
        const float32     half     = kHandleSize.toScreen() * 0.5f;
        const ImVec2      center{ origin._x + ( box._left + box._right ) * 0.5f, origin._y + ( box._top + box._bottom ) * 0.5f };
        const ImU32       color = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) );
        ImGui::SetCursorScreenPos( ImVec2{ center.x - half, center.y - half } );
        bool bDropped{};
        {
            const ScopedEditorID idScope( "layouthandle" );
            EditorWidgets::invisibleButton( "##reorder", EditorSize::measured( half * 2.0f, half * 2.0f ) );
            EditorAutomationTags::record( "uipreview.handle.reorder" );
            ImGui::GetWindowDrawList()->AddCircleFilled( center, half, color );
            if ( ImGui::IsItemActivated() )
                _bLayoutDragging = SW_TRUE;
            if ( ImGui::IsItemActive() && _bLayoutDragging )
                ImGui::GetWindowDrawList()->AddLine( center, ImGui::GetMousePos(), color, 2.0f ); // 놓일 위치 — 놓을 때까지 트리는 그대로다
            bDropped = ImGui::IsItemDeactivated() && _bLayoutDragging;
        }
        if ( bDropped == false )
            return;
        _bLayoutDragging   = SW_FALSE;
        const ImVec2 mouse = ImGui::GetMousePos();
        _model.dropLayoutHandle( tree, *pWidget, UIPreviewLogic::mapImageToUI( float2{ mouse.x - origin._x, mouse.y - origin._y }, drawSize, viewport ) );
    }

    void UIPreviewPanel::finishSlotField( Widget& widget, const PropertyInfo& slotProp, const string& frameText, bool bChanged, bool bImmediate )
    {
        if ( ImGui::IsItemActivated() )
            _slotFieldBaseline = frameText;
        const bool bCommit = bImmediate ? bChanged : ImGui::IsItemDeactivatedAfterEdit();
        if ( bCommit == false )
            return;
        const string& oldText = bImmediate ? frameText : _slotFieldBaseline;
        (void)_model.commitSlotEdit( _model.getSelectedOrdinal(), oldText, UIPreviewLogic::formatWidgetProperty( widget, slotProp ) ); // 같으면 남기지 않는다
    }

    struct UIPreviewPanel::SlotFieldPass
    {
        static constexpr float32 kDragSpeed   = 0.5f;
        static constexpr float32 kAnchorSpeed = 0.005f;
        static constexpr uint16  kOneSpan     = 1;

        UIPreviewPanel&     _panel;
        Widget&             _widget;
        const PropertyInfo& _slotProp;
        EditorListFilter    _filter;
        WidgetLayoutSlot    _slot;            ///< 컨트롤 하나가 고치는 슬롯 사본. 컨트롤마다 위젯의 현재 슬롯으로 다시 채운다
        bool                _bDrawn{ false }; ///< 바로 앞 field 를 그렸다 — 그리지 않았으면 뒤의 툴팁이 남의 위젯에 붙지 않게 건너뛴다

        /** @brief 컨트롤 하나 = 슬롯 사본을 @p draw 가 고치고(고쳤으면 true), 바뀌면 바로 위젯에 넣고(레이아웃이 따라 움직인다), 편집을 맺는다. */
        template <typename Draw>
        void field( const utf8* pMark, const utf8* pLabel, bool bImmediate, Draw&& draw )
        {
            // 인스펙터 검색어가 레이블에 없으면 그리지 않는다(언리얼 Details 의 검색이 슬롯 범주의 행도 거르는 것과 같다).
            _bDrawn = _filter.matches( pLabel );
            if ( _bDrawn == false )
                return;
            _slot = _widget.getLayoutSlot();
            // 이름표는 행 앞 열에 — 칸에 보이는 이름표를 주면 오른쪽에 붙는다. 칸 id 는 표시 이름(pMark)마다 따로다.
            EditorWidgets::drawPropertyRowLabel( pLabel );
            bool bChanged{};
            {
                const ScopedEditorID idScope( pMark );
                bChanged = draw( _slot, SW_WIDGET_ID( "##value" ) );
            }
            // 고치기 전 슬롯 글은 끌기를 시작한 프레임과 한 번에 끝나는 편집에만 쓴다 — 컨트롤마다 프레임마다 직렬화하지 않는다. 위젯은 아래 `setLayoutSlot` 전이라 아직 옛 값이다.
            const bool   bNeedBefore = ImGui::IsItemActivated() || ( bChanged && bImmediate );
            const string beforeText  = bNeedBefore ? UIPreviewLogic::formatWidgetProperty( _widget, _slotProp ) : string{};
            if ( bChanged )
                _widget.setLayoutSlot( _slot );
            EditorAutomationTags::recordFormat( "uipreview.slot.%#", pMark );
            _panel.finishSlotField( _widget, _slotProp, beforeText, bChanged, bImmediate );
        }

        void tooltip( const utf8* pTooltip ) const
        {
            if ( _bDrawn )
                EditorWidgets::drawTooltip( pTooltip );
        }

        void drawPaddingAlignment()
        {
            field( "padding", SW_LOCKEY( "EditorUIPreview", "SlotPadding" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat4( id, s._padding.data(), kDragSpeed ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotPaddingTip" ) );
            field( "halign", SW_LOCKEY( "EditorUIPreview", "SlotHorizontalAlignment" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::comboEnum( id, s._horizontalAlignment ); } );
            field( "valign", SW_LOCKEY( "EditorUIPreview", "SlotVerticalAlignment" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::comboEnum( id, s._verticalAlignment ); } );
        }

        void drawBoxSize()
        {
            field( "sizerule", SW_LOCKEY( "EditorUIPreview", "SlotSizeRule" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::comboEnum( id, s._sizeRule ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotSizeRuleTip" ) );
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _slot._sizeRule != UISizeRule::Fill );
                field( "fillweight", SW_LOCKEY( "EditorUIPreview", "SlotFillWeight" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
                { return EditorWidgets::dragFloat( id, &s._fillWeight, EditorWidgets::kFineDragSpeed, 0.0f, kMaxFillWeight ); } );
            }
        }

        void drawGrid()
        {
            field( "row", SW_LOCKEY( "EditorUIPreview", "SlotRow" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._row, EditorWidgets::kDefaultDragSpeed ); } );
            field( "column", SW_LOCKEY( "EditorUIPreview", "SlotColumn" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._column, EditorWidgets::kDefaultDragSpeed ); } );
            field( "rowspan", SW_LOCKEY( "EditorUIPreview", "SlotRowSpan" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._rowSpan, EditorWidgets::kDefaultDragSpeed, &kOneSpan ); } );
            field( "columnspan", SW_LOCKEY( "EditorUIPreview", "SlotColumnSpan" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._columnSpan, EditorWidgets::kDefaultDragSpeed, &kOneSpan ); } );
        }

        /** @brief 앵커 프리셋(UMG 의 앵커 드롭다운)입니다. 앵커만 바꾸고 위젯은 제자리에 둡니다. 지금 앵커와 맞는 프리셋이 없으면 모르는 값으로 보입니다. */
        void drawAnchorPreset()
        {
            field( "anchorpreset", SW_LOCKEY( "EditorUIPreview", "SlotAnchorPreset" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            {
                optional<UIPreviewAnchorPreset> picked = UIPreviewLogic::findAnchorPreset( s );
                if ( EditorWidgets::comboEnum( id, picked ) == false )
                    return false;
                return UIPreviewLogic::applyAnchorPreset( s, *picked, UIPreviewLogic::makeParentLocalRect( _widget ), _widget.getParent()->getGeometry()._size );
            } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotAnchorPresetTip" ) );
        }

        void drawCanvas()
        {
            drawAnchorPreset();
            field( "anchormin", SW_LOCKEY( "EditorUIPreview", "SlotAnchorMin" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat2( id, s._anchorMin.data(), kAnchorSpeed, 0.0f, 1.0f ); } );
            field( "anchormax", SW_LOCKEY( "EditorUIPreview", "SlotAnchorMax" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat2( id, s._anchorMax.data(), kAnchorSpeed, 0.0f, 1.0f ); } );
            field( "offsetmin", SW_LOCKEY( "EditorUIPreview", "SlotOffsetMin" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat2( id, s._offsetMin.data(), kDragSpeed ); } );
            field( "offsetmax", SW_LOCKEY( "EditorUIPreview", "SlotOffsetMax" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat2( id, s._offsetMax.data(), kDragSpeed ); } );
            field( "autosize", SW_LOCKEY( "EditorUIPreview", "SlotAutoSize" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::drawToggle( { EditorToggleType::Checkbox, id.c_str(), &s._bAutoSize } ); } );
            field( "growh", SW_LOCKEY( "EditorUIPreview", "SlotGrowHorizontal" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::comboEnum( id, s._growHorizontal ); } );
            field( "growv", SW_LOCKEY( "EditorUIPreview", "SlotGrowVertical" ), true, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::comboEnum( id, s._growVertical ); } );
            field( "zorder", SW_LOCKEY( "EditorUIPreview", "SlotZOrder" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_S16, &s._zOrder, EditorWidgets::kDefaultDragSpeed ); } );
        }

        /** @brief 크기 덮어쓰기 · 최소 · 최대입니다. 모든 패널이 읽습니다(UMG 의 SizeBox 를 슬롯 필드로 옮긴 것). */
        void drawSizeOverrides()
        {
            field( "width", SW_LOCKEY( "EditorUIPreview", "SlotWidthOverride" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat( id, &s._widthOverride, kDragSpeed, 0.0f, kMaxSlotSize ); } );
            field( "height", SW_LOCKEY( "EditorUIPreview", "SlotHeightOverride" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat( id, &s._heightOverride, kDragSpeed, 0.0f, kMaxSlotSize ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotOverrideTip" ) );
            field( "minsize", SW_LOCKEY( "EditorUIPreview", "SlotMinSize" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat2( id, s._minSize.data(), kDragSpeed, 0.0f, kMaxSlotSize ); } );
            field( "maxsize", SW_LOCKEY( "EditorUIPreview", "SlotMaxSize" ), false, [&]( WidgetLayoutSlot& s, EditorWidgets::WidgetID id )
            { return EditorWidgets::dragFloat2( id, s._maxSize.data(), kDragSpeed, 0.0f, kMaxSlotSize ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotMaxSizeTip" ) );
        }
    };

    void UIPreviewPanel::drawSlotSection( Widget& widget )
    {
        const UIPreviewLogic::SlotParams params = UIPreviewLogic::findSlotProperties( widget );
        if ( params._bSizeOverride == false )
            return; // 루트 — 부모가 없어 슬롯을 읽는 쪽이 없다
        const PropertyInfo* pSlotProp = UIPreviewLogic::findWidgetProperty( widget, Widget::getLayoutSlotPropertyName().get() );
        if ( pSlotProp == nullptr )
            return;
        const TypeInfo*                          pParentType = widget.getParent()->getTypeInfo();
        StringBuilder<constant::buffer::kMax256> header;
        header.appendFormat( "%# (%#)###uipreviewslot", SW_LOCKEY( "EditorUIPreview", "SlotHeader" ), pParentType != nullptr ? pParentType->_name.c_str() : "Panel" );
        const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, header.c_str(), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;

        SlotFieldPass pass{ *this, widget, *pSlotProp, EditorListFilter{ _grid.getFilterText() }, widget.getLayoutSlot() };
        if ( params._bPaddingAlignment )
            pass.drawPaddingAlignment();
        if ( params._bBoxSize )
            pass.drawBoxSize();
        if ( params._bGrid )
            pass.drawGrid();
        if ( params._bCanvas )
            pass.drawCanvas();
        pass.drawSizeOverrides();
        ImGui::Separator();
    }

    void UIPreviewPanel::drawWidgetList( UIScreen& screen )
    {
        const vector<UIPreviewWidgetRow>& listRow = _model.updateWidgetRows( screen.getTree() );
        const EditorListFilter            filter{ _treeFilter.c_str() };
        UIPreviewLogic::filterWidgetRows( listRow, filter, _listTreeRow );
        (void)EditorWidgets::drawFilterBar( "##uipreviewtreefilter", _treeFilter, nullptr, static_cast<uint32>( _listTreeRow.size() ), static_cast<uint32>( listRow.size() ), nullptr, "uipreview.tree.filter" );
        if ( _listTreeRow.empty() )
            EditorWidgets::drawNoSearchResultHint( filter.getText() );
        // 팔레트를 끄는 중일 때만 줄마다 놓을 자리를 연다 — 끌지 않는 프레임에 줄마다 위젯 찾기 · 페이로드 보기를 하지 않는다.
        string            draggedType;
        const bool        bPaletteDragging = peekPaletteType( draggedType );
        EditorVirtualList list( static_cast<int32>( _listTreeRow.size() ) ); // 위젯 수만큼 줄이 늘어도 보이는 줄만 그린다
        while ( list.step() )
        {
            for ( int32 position = list.getBegin(); position < list.getEnd(); ++position )
            {
                const uint32              ordinal = _listTreeRow[static_cast<size_t>( position )];
                const UIPreviewWidgetRow& row     = listRow[ordinal];
                const ScopedEditorID      idScope( reinterpret_cast<const void*>( static_cast<uintptr_t>( row._widget.getKey() ) ) ); // 위젯 토큰 키 — 줄이 토큰을 들고 있어 유일하다
                const ScopedEditorChrome  indentScope = EditorChrome::beginIndent( EditorPx{ kIndentPerLevel * static_cast<float32>( row._depth ) + kMinIndent } );
                if ( EditorWidgets::drawSelectable( { row._label.c_str(), row._widget == _model.getSelected() } ) )
                    _model.select( row._widget, ordinal );
                if ( EditorAutomationTags::isEnabled() )
                {
                    EditorAutomationTags::recordFormat( "uipreview.row.%#", ordinal );
                    const Widget* pWidget = screen.getTree().findWidgetByID( row._widget );
                    if ( pWidget != nullptr && pWidget->getName().empty() == false )
                        EditorAutomationTags::recordFormat( "uipreview.widget.%#", pWidget->getName().c_str() );
                }
                if ( bPaletteDragging )
                    acceptPaletteDrop( screen, draggedType, screen.getTree().findWidgetByID( row._widget ) ); // 팔레트 항목을 이 줄에 놓는다
            }
        }
    }

    void UIPreviewPanel::drawInspector( UIScreen& screen )
    {
        Widget* pWidget = screen.getTree().findWidgetByID( _model.getSelected() );
        if ( pWidget == nullptr || pWidget->getTypeInfo() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "SelectAWidgetToEditItsProperties" ) );
            return;
        }
        _model.syncBaseline( *pWidget );
        // 검색창이 맨 위다(언리얼 Details 처럼) — 슬롯 구역도 이 검색어로 거른다.
        _grid.drawSearchBar( "uipreview.inspector.search" );
        drawSlotSection( *pWidget );
        EditorPropertyGridTarget target{};
        target._pInstance = pWidget;
        target._pType     = pWidget->getTypeInfo();
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &UIPreviewViewModel::onPropertyEdited, &_model );
        _grid.drawProperties( target, nullptr, vector<hashed_string>{} );
    }

    void UIPreviewPanel::feedPointer( UIScreen& screen, const float2& drawSize, const float2& origin, bool bHovered )
    {
        // 에디터 포인터를 UI 단위로 옮겨 모델에 넘긴다 — 모델은 에디터 입력을 모른다. 버튼 순서는 `UIPreviewPointerInput` 의 것(왼쪽 · 오른쪽 · 가운데)이다.
        static constexpr MouseButton kArrButton[UIPreviewPointerInput::kButtonCount] = { MouseButton::Left, MouseButton::Right, MouseButton::Middle };
        const EditorPointerState     pointer                                         = EditorInputGUI::getPointerState();
        UIPreviewPointerInput        input{};
        input._position = UIPreviewLogic::mapImageToUI( float2{ pointer._position._x - origin._x, pointer._position._y - origin._y }, drawSize, _model.getViewport() );
        input._wheel    = pointer._wheel;
        input._bHovered = bHovered;
        for ( uint32 buttonIndex = 0; buttonIndex < UIPreviewPointerInput::kButtonCount; ++buttonIndex )
        {
            input._arrPressed[buttonIndex]  = pointer.wasPressed( kArrButton[buttonIndex] );
            input._arrReleased[buttonIndex] = pointer.wasReleased( kArrButton[buttonIndex] );
        }
        _model.feedPointer( screen, input );
    }

    void UIPreviewPanel::drawImage( UIScreen& screen )
    {
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##uipreviewimage", EditorSize::inherit(), ImGuiChildFlags_Borders );
        const UIViewport&       viewport   = _model.getViewport();
        const bool              bInteract  = _model.isInteracting();
        const Widget*           pSelected  = screen.getTree().findWidgetByID( _model.getSelected() );
        if ( pSelected != nullptr )
        {
            const UIRect bounds = pSelected->getGeometry().computeScreenBounds();
            ImGui::Text( "%s  (%.0f, %.0f)  %.0f x %.0f", pSelected->getName().empty() ? SW_LOCKEY( "EditorUIPreview", "Unnamed" ) : pSelected->getName().c_str(),
                         static_cast<float64>( bounds._left ), static_cast<float64>( bounds._top ), static_cast<float64>( bounds._right - bounds._left ),
                         static_cast<float64>( bounds._bottom - bounds._top ) );
        }
        else
        {
            fixed_string<constant::buffer::kMax32> width;
            fixed_string<constant::buffer::kMax32> height;
            fixed_string<constant::buffer::kMax32> scale;
            formatstring( width, "%.0f", static_cast<float64>( viewport._size._x ) );
            formatstring( height, "%.0f", static_cast<float64>( viewport._size._y ) );
            formatstring( scale, "%.2f", static_cast<float64>( viewport._uiScale ) );
            const string hint = SW_LOCKEYFORMAT( "EditorUIPreview", "SelectWidgetHint",
                                                 TextArgumentList().addText( "width", width.c_str() ).addText( "height", height.c_str() ).addText( "scale", scale.c_str() ) );
            ImGui::TextDisabled( "%s", hint.c_str() );
        }
        if ( _image.getTextureID() == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorUIPreview", "WaitingForTexture" ) );
            return;
        }
        const ImVec2 avail    = ImGui::GetContentRegionAvail();
        const float2 drawSize = UIPreviewLogic::fitImage( viewport._physicalSize, float2{ avail.x, avail.y } );
        const ImVec2 cursor   = ImGui::GetCursorScreenPos();
        const float2 origin{ cursor.x, cursor.y };
        EditorWidgets::image( _image.getTextureID(), EditorSize::measured( drawSize._x, drawSize._y ) );
        const bool bImageHovered = ImGui::IsItemHovered();
        EditorAutomationTags::record( "uipreview.image" );
        string draggedType;
        if ( bInteract == false && peekPaletteType( draggedType ) )
        {
            // 팔레트 항목을 이미지 위에 놓는다 — 놓은 점 아래 위젯이 받는 쪽을 정한다(패널이면 그 안, 아니면 그 뒤). 붙지 않을 자리면 놓을 자리를 열지 않는다(R11).
            const float2  mouse   = EditorInputGUI::getPointerState()._position;
            const float2  point   = UIPreviewLogic::mapImageToUI( float2{ mouse._x - origin._x, mouse._y - origin._y }, drawSize, viewport );
            Widget* const pTarget = screen.getTree().findWidgetByID( UIPreviewLogic::findWidgetAt( screen.getTree(), point ) );
            acceptPaletteDrop( screen, draggedType, pTarget );
        }
        // 이미지 클릭으로 고르기는 손잡이를 그린 뒤에 정한다 — 손잡이는 이미지 위에 겹쳐 있어, 여기서 바로 고르면 손잡이를 누른 클릭이 그 아래 위젯(자식)을
        // 골라 손잡이가 사라지고 끌기가 시작되지 않는다.
        const bool bImageClicked = bInteract == false && EditorInputGUI::wasItemClicked();
        if ( bInteract )
            feedPointer( screen, drawSize, origin, bImageHovered );

        // 겹쳐 그리기 — 레이아웃 사각형 · 고른 위젯 · 안전 영역(이미지 위 ImGui 선, 캔버스는 바꾸지 않는다).
        ImDrawList* pDraw   = ImGui::GetWindowDrawList();
        const auto  drawBox = [pDraw, origin]( const UIRect& rect, ImU32 color, float32 thickness )
        {
            pDraw->AddRect( ImVec2{ origin._x + rect._left, origin._y + rect._top }, ImVec2{ origin._x + rect._right, origin._y + rect._bottom }, color, 0.0f, 0, thickness );
        };
        if ( _bShowLayout == SW_TRUE )
        {
            UIPreviewLogic::collectVisibleBounds( screen.getTree(), _listLayoutRect );
            for ( const UIRect& bounds : _listLayoutRect )
            {
                drawBox( UIPreviewLogic::mapUIToImage( bounds, drawSize, viewport ), EditorColorUtil::toImU32( getLayoutColor() ), 1.0f );
            }
        }
        if ( pSelected != nullptr )
            drawBox( UIPreviewLogic::mapUIToImage( pSelected->getGeometry().computeScreenBounds(), drawSize, viewport ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ), 2.0f );
        UIRect safeZone{};
        if ( UIPreviewLogic::tryGetSafeZoneRect( viewport, safeZone ) )
            drawBox( UIPreviewLogic::mapUIToImage( safeZone, drawSize, viewport ), EditorColorUtil::toImU32( getSafeZoneColor() ), 1.0f );
        // 끄는 도중 선택이 바뀌거나(Undo · 핫 리로드) 입력 흉내를 켜면 손잡이가 그려지지 않아 끝을 알 수 없다 — 깃발이 남으면 이미지 클릭 고르기가 영영 꺼진다. 아무것도 잡고 있지 않으면 내린다.
        if ( ImGui::IsAnyItemActive() == false )
        {
            _bSlotDragging   = SW_FALSE;
            _bLayoutDragging = SW_FALSE;
        }
        // 캔버스 자식의 슬롯 손잡이(옮기기 · 네 변) — 끌면 슬롯의 오프셋이 바뀌고 놓으면 되돌리기 항목 하나가 쌓인다. 입력 흉내 중에는 숨긴다(포인터를 가로채지 않게).
        if ( bInteract == false )
        {
            drawSlotHandles( screen, drawSize, origin );
            drawLayoutHandle( screen, drawSize, origin );
        }
        const bool bSelectWidgetByClick = bImageClicked && _bSlotDragging == false && _bLayoutDragging == false;
        if ( bSelectWidgetByClick )
        {
            const ImVec2 mouse = ImGui::GetMousePos();
            _model.selectAt( screen.getTree(), UIPreviewLogic::mapImageToUI( float2{ mouse.x - origin._x, mouse.y - origin._y }, drawSize, viewport ) );
        }
    }

    void UIPreviewPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        if ( UIPreviewViewModel::isUIRunning() == false ) // UI 시스템은 ViewModel 이 찾는다
        {
            _model.resetWatchValues();
            drawEmptyState( SW_LOCKEY( "EditorUIPreview", "UINotRunning" ) );
            return;
        }
        if ( isDocumentLoaded() == false )
        {
            _model.resetWatchValues(); // 앞 문서의 값을 새 문서의 것으로 읽지 않게
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "ReadingDocument" ) );
            return;
        }
        drawToolbar();
        const bool bBuiltNow = _model.syncPreview( getLoadedAssetPath() ); // 렌더 텍스처를 바꾸면 그 전에 releaseTexture 를 부른다
        _model.syncLanguage();                                             // 첫 레이아웃 앞에 건다 — 뒤에 걸면 트리를 두 번 잰다
        if ( bBuiltNow )
        {
            // 짓기 · 첫 레이아웃 · 목록과 팔레트의 첫 그리기를 한 프레임에 몰지 않는다. 트리는 이 프레임 뒤의 UI 갱신이 재고, 내용은 다음 프레임부터 그린다.
            _model.resetWatchValues();
            drawPreparingContent();
            return;
        }
        _image.sync( _model.findTargetTexture() );
        UIScreen* pScreen = _model.findPreviewScreen();
        if ( pScreen != nullptr )
        {
            _model.syncTree( *pScreen, isDocumentDirty() );
            drawInteractionBar( *pScreen );
            drawAnimationBar( *pScreen );
        }
        ImGui::Separator();
        if ( pScreen == nullptr )
        {
            _model.resetWatchValues();
            EditorWidgets::drawEmptyHint( _model.getError().empty() ? SW_LOCKEY( "EditorUIPreview", "EnterPathHint" ) : _model.getError().c_str() );
            return;
        }

        // 왼쪽 영역: 위젯 트리, 팔레트, 고른 위젯의 프로퍼티(인스펙터)를 위에서 아래로. 오른쪽: 미리보기 이미지.
        {
            const ScopedEditorChild leftScope     = EditorWidgets::beginChild( "##uipreviewleft", EditorSize{ EditorWidth::columns( kLeftColumns ), EditorHeight::inherit() }, ImGuiChildFlags_None );
            const float32           treeHeight    = ImGui::GetContentRegionAvail().y * kTreeRatio;
            const float32           paletteHeight = ImGui::GetContentRegionAvail().y * kPaletteRatio;
            {
                const ScopedEditorChild childScope = EditorWidgets::beginChild( "##uipreviewtree", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( treeHeight ) }, ImGuiChildFlags_Borders );
                drawWidgetList( *pScreen );
            }
            {
                const ScopedEditorChild childScope = EditorWidgets::beginChild( "##uipreviewpalette", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( paletteHeight ) }, ImGuiChildFlags_Borders );
                drawPalette( *pScreen );
            }
            {
                const ScopedEditorChild childScope = EditorWidgets::beginChild( "##uipreviewinspector", EditorSize::inherit(), ImGuiChildFlags_Borders );
                drawInspector( *pScreen );
            }
        }
        ImGui::SameLine();
        drawImage( *pScreen );
        // 관찰 값은 자동화만 읽는데 위젯 트리를 다 훑는다.
        if ( EditorAutomationTags::isEnabled() )
            _model.updateWatchValues( pScreen, isDocumentDirty(), _image.getTextureID() != nullptr );
    }
} // namespace sw::editor
