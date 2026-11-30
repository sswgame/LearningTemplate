#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Backend/ImGuiRenderer.h"
#include "Editor/Common/Config/EditorToolDefaults.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorViewSurface.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Widgets/PropertyGrid/EditorPropertyGrid.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorDragPayload.h"
#include "Editor/Panels/UIPreview/Model/UIPreviewViewModel.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/Screen/UIOffscreenScreensSubsystem.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetNavigation.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include <imgui.h>

namespace sw
{
    struct PropertyInfo;

    class IRHIDevice;
    class UIScreen;
    class UISubsystem;
    class UIThemeSubsystem;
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
     *          고른 위젯의 프로퍼티는 `EditorPropertyGrid` 로 고치고, 고칠 때마다 되돌리기 항목이 하나 쌓입니다(`EditorTransaction::push`). Ctrl+S 나 Save 는 `UIDocumentWriter` 로
     *          문서를 다시 씁니다 — 파일 감시가 미리보기를 다시 만든다. 입력 흉내(마우스 호버 · 클릭 · 탐색 방향)와 애니메이션 재생은 미리보기 트리의 값을 바꾸므로, 그 뒤에는
     *          Reload 로 문서 값을 되찾을 때까지 저장을 막는다(바뀐 슬라이더 값 · 애니메이션 중간 값이 문서에 쓰이지 않게 한다).
     *
     *          디자이너(유니티 UI Builder 의 Library · UMG 의 Palette 와 Canvas 슬롯 손잡이): 팔레트는 만들 수 있는 모든 `Widget` 타입이고, 항목을 트리 줄이나 이미지에 끌어 놓거나
     *          Add 로 고른 위젯에 붙인다(패널이면 그 안, 아니면 그 뒤). Delete 는 고른 위젯과 그 자식을 지우며 Undo 가 같은 위젯을 같은 위치에 되돌린다. 부모가 캔버스 패널인
     *          위젯에는 슬롯 손잡이(가운데 옮기기 · 네 변)가 떠서 끌면 `_slot` 의 오프셋이 바뀐다. 구조를 고치면 문서 순서 번호가 밀리므로 되돌리기 항목은 부모의 번호와 자식 번호로 위치를 가리키고,
     *          지운 위젯은 되돌리기 항목이 쥔다. 구조 편집은 입력 흉내 · 애니메이션과 달리 문서를 바꾸는 편집이라 저장을 막지 않는다.
     *          판단(뷰포트 · 맞춤 · 점 옮기기 · 트리 줄 · 언어 목록 · 속성 텍스트 · 끼우기 · 분리하기 · 슬롯 끌기)은 `UIPreviewLogic`(ImGui 없음 — EditorTest).
     *          여는 길은 문서 기반(`EditorDocumentPanel`, UIDocument 종류)이다 — 경로 칸 · 콘텐츠 브라우저 · Quick Open · `asset.openScratch` 가 모두 워크스페이스 포커스로 열고,
     *          미저장 편집이 있으면 바꾸기 전에 묻는다. 예전에는 포커스 확인을 모델이 따로 들고(`consumeWorkspaceFocusKey`) 다른 문서를 열면 편집을 경고만 남기고 버렸다.
     *          상태 · 명령(문서 · 화면 · 보기 설정 · 고름 · 입력 흉내 · 애니메이션 · 되돌리기 · 저장)은 모델(`UIPreviewViewModel`, ImGui 없음)이 갖고, 이 패널은 ImGui 로 그리고
     *          입력을 모델 명령으로 옮기며 ImGui 텍스처 등록만 직접 든다(뷰).
     */
    class UIPreviewPanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "ui_preview";
        /** @brief 처음 패널 크기를 정하는 글 칸 수입니다(폭 · 높이). */
        static constexpr float32 kInitialTextWidth  = 147.0f;
        static constexpr float32 kInitialTextHeight = 36.0f;

        UIPreviewPanel();
        ~UIPreviewPanel() override;

        void             drawDocumentContent() override;
        EditorTextExtent getInitialPanelSize() const override { return EditorTextExtent::ofText( kInitialTextWidth, kInitialTextHeight ); }
        /** @brief 미리보기 화면을 닫고 ImGui 텍스처를 놓습니다. */
        void shutdown() override;

        /** @brief 마지막으로 그린 프레임의 값입니다(자동화 감시 값). */
        const UIPreviewWatchValues& getWatchValues() const { return _model.getWatchValues(); }

    protected:
        /** @brief 고친 문서를 `UIDocumentWriter` 로 파일에 씁니다. 입력 흉내나 애니메이션으로 트리 값이 바뀐 상태면 `canSaveDocument` 가 막습니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 문서를 읽었고(기반) 미리보기 트리가 문서 값 그대로일 때만(모델) 저장합니다. */
        [[nodiscard]] bool canSaveDocument() const override;
        /** @brief 받아들인 문서(없으면 처음 문서)를 미리볼 문서로 정하고 미리보기를 닫습니다 — 다음 그리기의 `syncPreview` 가 디스크에서 다시 짓는다. 고친 값은 버린다. */
        ToolAssetLoadResult loadDocument() override;
        /** @brief 문서 기반의 구간에 더해, 활성 위젯이 풀렸으면 모델이 쥔 프로퍼티 편집 구간을 되돌리기 항목 하나로 맺습니다(감사 P0-1). */
        void flushDocumentInteraction() override;

    private:
        /** @brief Slot 필드 한 번 그리기의 상태(슬롯 사본 · 필터 · 직전 컨트롤을 그렸는지)와 컨트롤 그룹별 그리기입니다. */
        struct SlotFieldPass;

        /** @brief 모델이 문서 dirty 를 바꿀 때 부릅니다(패널의 dirty 가 원본 하나다). */
        void setDocumentDirty( bool bDirty );
        /** @brief 렌더 텍스처를 ImGui 텍스처로 등록합니다(핸들이 바뀌면 다시). */
        void syncTexture();
        void releaseTexture();
        void drawToolbar( const UIThemeSubsystem& themes );
        void drawLanguageCombo();
        void drawInteractionBar( UIScreen& screen );
        void drawAnimationBar( UIScreen& screen );
        void drawWidgetList( UIScreen& screen );
        void drawInspector( UIScreen& screen );
        void drawImage( UIScreen& screen );
        /** @brief 이번 프레임의 에디터 포인터를 UI 단위로 옮겨 모델의 입력 흉내에 넣습니다. */
        void feedPointer( UIScreen& screen, const float2& drawSize, const float2& origin, bool bHovered );
        /** @brief 그리드가 프로퍼티 하나를 고쳤다고 알립니다(모델이 되돌리기 항목을 남긴다). */
        void onPropertyEdited( const PropertyInfo& prop );

        // --- 디자이너: 팔레트 · 끌어 놓기 · 슬롯 손잡이 ---------------------------------------------------------------
        /** @brief 팔레트(위젯 타입 목록)를 그립니다. 항목을 끌어 트리 줄이나 이미지에 놓거나, 고른 뒤 Add 로 고른 위젯에 붙입니다. */
        void drawPalette( UIScreen& screen );
        /** @brief 트리 줄 @p pTarget 에 팔레트 항목을 놓을 수 있게 합니다(바로 앞에 그린 항목이 놓는 위치). */
        void acceptPaletteDrop( UIScreen& screen, Widget* pTarget );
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
        UIPreviewViewModel                     _model;               ///< 상태와 명령(ImGui 없음)
        EditorPropertyGrid                     _grid;                ///< 고른 위젯의 프로퍼티 그리드
        string                                 _paletteFilter;       ///< 팔레트 검색어
        vector<uint32>                         _listTreeRow;         ///< 위젯 목록에 보이는 줄 번호(그릴 때마다 채운다)
        vector<UIRect>                         _listLayoutRect;      ///< 레이아웃 사각형(그릴 때마다 채운다)
        fixed_string<constant::buffer::kMax64> _treeFilter;          ///< 위젯 목록 검색어
        string                                 _slotDragBaseline;    ///< 슬롯 손잡이를 끌기 시작할 때의 `_slot` 텍스트
        string                                 _slotFieldBaseline;   ///< Slot 필드 컨트롤을 끌기 시작할 때의 `_slot` 텍스트
        void*                                  _pTextureID;          ///< ImGui 텍스처 id(이 패널 소유)
        RHITextureHandle                       _texture;             ///< 그 id 의 RHI 텍스처
        optional<uint32>                       _slotDragOrdinal;     ///< 슬롯 손잡이를 끄는 위젯의 문서 순서 번호(고른 위젯이 없으면 비어 있다)
        bool                                   _bShowLayout;         ///< 레이아웃 사각형을 겹쳐 그린다 NOLINT(sw-bool-flag): 주소(`&`)를 넘긴다
        uint8                                  _bSlotDragging   : 1; ///< 슬롯 손잡이를 끄는 중인지
        uint8                                  _bLayoutDragging : 1; ///< 상자 · 격자 옮기기 손잡이를 끄는 중인지
    };

    SW_EDITOR_PANEL( UIPreviewPanel, UIPreviewPanel::kPanelID, EditorPanelCategory::Tool, 950 );

    namespace
    {
        struct UIPreviewPanelInternal
        {
            static constexpr float32 kLeftColumns          = 45.0f;
            static constexpr float32 kLanguageComboColumns = 20.0f; ///< 언어 콤보 폭(글자 칸) — 줄바꿈 판단과 폭이 같은 값을 쓴다
            static constexpr float32 kIndentPerLevel       = 12.0f;
            static constexpr float32 kTreeRatio            = 0.28f; ///< 왼쪽 영역에서 위젯 트리가 차지하는 높이 비율
            static constexpr float32 kPaletteRatio         = 0.22f; ///< 팔레트가 차지하는 높이 비율(나머지는 인스펙터)
            static constexpr float32 kHandleSize           = 9.0f;  ///< 슬롯 손잡이 한 변(96 DPI 픽셀)
            /** @brief 레이아웃 사각형 · 안전 영역 선의 색입니다(테마 토큰 — 정보색 · 오류색을 반투명으로). */
            static Color getLayoutColor() { return SW_THEME_COLOR( "Signal", "Info" ).withAlpha( 0.45f ); }
            static Color getSafeZoneColor() { return SW_THEME_COLOR( "Signal", "Error" ).withAlpha( 0.8f ); }

            /** @brief 팔레트 위젯 타입 끌기가 진행 중이면 그 타입 이름을 @p outTypeName 에 담고 true 입니다(놓을 자리를 열지 않는다 — R11 의 거르기 입구). */
            static bool peekPaletteType( string& outTypeName )
            {
                EditorDragPayload payload{};
                return EditorInputGUI::peekPayload( EditorPayloadKindSet{ EditorPayloadKind::WidgetType }, payload ) &&
                       EditorDragPayload::findName( EditorPayloadKind::WidgetType, payload._id, outTypeName );
            }

            /** @brief 직전 항목에 팔레트 위젯 타입({WidgetType, 이름 id})이 놓였으면 그 타입 이름을 @p outTypeName 에 담고 true 입니다. `peekPaletteType` 으로 거른 뒤에 부른다. */
            static bool acceptPaletteType( string& outTypeName )
            {
                EditorDragPayload payload{};
                if ( EditorInputGUI::acceptDrop( EditorPayloadKindSet{ EditorPayloadKind::WidgetType }, payload ) == false )
                    return false;
                return EditorDragPayload::findName( EditorPayloadKind::WidgetType, payload._id, outTypeName );
            }

            /** @brief 열린 패널의 감시 값 값을 읽습니다. 닫혔거나 문서가 없으면 false 입니다. */
            [[nodiscard]] static const UIPreviewWatchValues* findWatchValues()
            {
                const UIPreviewPanel* pPanel             = EditorPanelRegistrySubsystem::findPanelInEditorScope<UIPreviewPanel>();
                const bool            bValuesUnavailable = pPanel == nullptr || pPanel->isOpen() == false || pPanel->getWatchValues()._bValid == false;
                if ( bValuesUnavailable )
                    return nullptr;
                return &pPanel->getWatchValues();
            }

            [[nodiscard]] static bool readWidgetCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_widgetCount );
                return true;
            }

            [[nodiscard]] static bool readFirstTextBytes( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_firstTextBytes );
                return true;
            }

            [[nodiscard]] static bool readRightToLeft( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = pValues->_bRightToLeft ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readHoveredOrdinal( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_hoveredOrdinal );
                return true;
            }

            [[nodiscard]] static bool readHoveredFocusable( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = pValues->_bHoveredFocusable ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readFocusedOrdinal( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_focusedOrdinal );
                return true;
            }

            [[nodiscard]] static bool readSelectedOpacity( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr || pValues->_bSelectedValid == false )
                    return false;
                outValue = static_cast<float64>( pValues->_selectedOpacity );
                return true;
            }

            [[nodiscard]] static bool readDirty( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = pValues->_bDirty ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readAnimationTime( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_animationTime );
                return true;
            }

            [[nodiscard]] static bool readAnimationPlaying( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = pValues->_bAnimationPlaying ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readTextureReady( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = pValues->_bTextureReady ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readReloadedAfterSave( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = pValues->_bReloadedAfterSave ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readSlotEditable( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr || pValues->_bSelectedValid == false )
                    return false;
                outValue = pValues->_bSlotEditable ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readSelectedOffsetMinX( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr || pValues->_bSelectedValid == false )
                    return false;
                outValue = static_cast<float64>( pValues->_selectedOffsetMinX );
                return true;
            }

            [[nodiscard]] static bool readPaletteCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_paletteCount );
                return true;
            }

            [[nodiscard]] static bool readSlotEditCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_slotEditCount );
                return true;
            }

            [[nodiscard]] static bool readLanguageIndex( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UIPreviewWatchValues* pValues = findWatchValues();
                if ( pValues == nullptr )
                    return false;
                outValue = static_cast<float64>( pValues->_languageIndex );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorUIPreviewWidgetCount, "Editor.UIPreviewWidgetCount", "Widgets in the UI Preview tree (no value while the panel is closed or has no document)",
                         &UIPreviewPanelInternal::readWidgetCount, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewFirstTextBytes, "Editor.UIPreviewFirstTextBytes",
                         "UTF-8 bytes of the displayed text of the first text widget in the UI Preview (longer in an expanding pseudo-language)",
                         &UIPreviewPanelInternal::readFirstTextBytes, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewRightToLeft, "Editor.UIPreviewRightToLeft", "1 when the UI Preview root lays out right to left (qps-plocm)",
                         &UIPreviewPanelInternal::readRightToLeft, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewHoveredOrdinal, "Editor.UIPreviewHoveredOrdinal",
                         "Document-order index of the widget under the simulated pointer in the UI Preview, -1 when none", &UIPreviewPanelInternal::readHoveredOrdinal, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewHoveredFocusable, "Editor.UIPreviewHoveredFocusable", "1 when the widget under the simulated pointer can take focus (a button)",
                         &UIPreviewPanelInternal::readHoveredFocusable, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewFocusedOrdinal, "Editor.UIPreviewFocusedOrdinal",
                         "Document-order index of the focused widget in the UI Preview (set by the navigation buttons), -1 when none", &UIPreviewPanelInternal::readFocusedOrdinal, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSelectedOpacity, "Editor.UIPreviewSelectedOpacity", "Opacity of the widget selected in the UI Preview (no value without a selection)",
                         &UIPreviewPanelInternal::readSelectedOpacity, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewDirty, "Editor.UIPreviewDirty", "1 when the UI Preview has edits not yet written to the document",
                         &UIPreviewPanelInternal::readDirty, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewAnimationTime, "Editor.UIPreviewAnimationTime", "Playback time (seconds) of the animation chosen in the UI Preview, 0 when it is not playing",
                         &UIPreviewPanelInternal::readAnimationTime, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewAnimationPlaying, "Editor.UIPreviewAnimationPlaying", "1 while the animation chosen in the UI Preview is playing (a paused one counts as stopped)",
                         &UIPreviewPanelInternal::readAnimationPlaying, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewTextureReady, "Editor.UIPreviewTextureReady", "1 once the UI Preview render texture is registered with ImGui and the picture is drawn",
                         &UIPreviewPanelInternal::readTextureReady, Render );
    // 활동 수 없음: 저장한 파일의 OS 파일 감시 알림 하나를 기다린다 — 알림 앞에 셀 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorUIPreviewReloadedAfterSave, "Editor.UIPreviewReloadedAfterSave",
                              "1 once the UI Preview rebuilt its tree from the file after the last Save (proves the write reached the document)",
                              &UIPreviewPanelInternal::readReloadedAfterSave, nullptr, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSlotEditable, "Editor.UIPreviewSlotEditable",
                         "1 when the selected widget's slot can be dragged by handles (its parent is a canvas panel); no value without a selection",
                         &UIPreviewPanelInternal::readSlotEditable, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSelectedOffsetMinX, "Editor.UIPreviewSelectedOffsetMinX", "Slot _offsetMin._x of the selected widget (a handle drag changes it)",
                         &UIPreviewPanelInternal::readSelectedOffsetMinX, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewPaletteCount, "Editor.UIPreviewPaletteCount", "Widget types the UI Preview palette lists (every constructible Widget subclass)",
                         &UIPreviewPanelInternal::readPaletteCount, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewSlotEditCount, "Editor.UIPreviewSlotEditCount",
                         "Slot edits applied in the UI Preview (canvas handles, Slot fields, box order and grid cell handles; one undo entry each)",
                         &UIPreviewPanelInternal::readSlotEditCount, Simulation );
    SW_AUTOMATION_WATCH( editorUIPreviewLanguageIndex, "Editor.UIPreviewLanguageIndex", "Row of the UI Preview language combo (0 = the game language)",
                         &UIPreviewPanelInternal::readLanguageIndex, Simulation );

    UIPreviewPanel::UIPreviewPanel()
        : EditorDocumentPanel( EditorAssetType{ UIDocumentAsset::kAssetType }, true )   // 열면 포커스가 없어도 처음 문서(에디터 도구 기본값)를 짓는다
        , _model{ UIPreviewViewModel::getDefaultDocument(), getDocumentCommandStack() } // 기반이 먼저 섰다 — 문서의 스택이 있다
        , _grid{}
        , _paletteFilter{}
        , _listTreeRow{}
        , _listLayoutRect{}
        , _treeFilter{}
        , _slotDragBaseline{}
        , _slotFieldBaseline{}
        , _pTextureID{ nullptr }
        , _texture{ 0 }
        , _slotDragOrdinal{}
        , _bShowLayout{ true }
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
            markDocumentDirty();
        else
        {
            clearDocumentDirty();
            captureDiskBaseline(); // 모델이 디스크 문서로 다시 지었다(바깥 변경의 핫 리로드도)
        }
    }

    void UIPreviewPanel::shutdown()
    {
        releaseTexture();
        _model.shutdown();
    }

    void UIPreviewPanel::releaseTexture()
    {
        if ( _pTextureID == nullptr )
            return;
        EditorViewSurface::unregisterImage( _pTextureID );
        _pTextureID = nullptr;
        _texture    = nullptr;
    }

    void UIPreviewPanel::syncTexture()
    {
        const RHITextureHandle texture = _model.findTargetTexture();
        if ( texture == _texture && _pTextureID != nullptr )
            return;
        releaseTexture();
        _pTextureID = EditorViewSurface::registerImage( texture ); // 렌더 스레드가 아직 만들지 않았으면 nullptr(다음 프레임)
        _texture    = _pTextureID != nullptr ? texture : RHITextureHandle{ 0 };
    }

    bool UIPreviewPanel::canSaveDocument() const
    {
        return EditorDocumentPanel::canSaveDocument() && _model.canSaveDocument();
    }

    bool UIPreviewPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer );
    }

    ToolAssetLoadResult UIPreviewPanel::loadDocument()
    {
        // 짓기는 다음 그리기의 `syncPreview` 가 한다 — 짓지 못하면 미리보기가 오류를 보이고 저장은 모델이 막는다(`UIPreviewViewModel::canSaveDocument`).
        _model.openDocument( acceptDocumentToLoad() );
        return ToolAssetLoadResult::Loaded;
    }

    void UIPreviewPanel::onPropertyEdited( const PropertyInfo& prop )
    {
        _model.onPropertyEdited( prop );
    }

    void UIPreviewPanel::flushDocumentInteraction()
    {
        EditorDocumentPanel::flushDocumentInteraction();
        if ( isWidgetInteractionActive() == false )
            _model.finishPropertyInteraction(); // 그리드 끌기 · 글 칸이 풀린 프레임이다 — 구간 하나가 되돌리기 항목 하나다
    }

    void UIPreviewPanel::drawLanguageCombo()
    {
        const string& language = _model.getLanguage();
        const string  preview  = language.empty() ? string( SW_LOCKEY( "EditorUIPreview", "GameLanguage" ) ) : language;
        EditorChrome::setNextItemWidthColumns( UIPreviewPanelInternal::kLanguageComboColumns );
        const EditorMenuScope combo = EditorWidgets::beginCombo( "##uipreviewlang", preview.c_str() );
        EditorSelfTestMarks::record( "uipreview.language" );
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
            EditorSelfTestMarks::recordFormat( "uipreview.language.%#", code.empty() ? "game" : code.c_str() );
        }
    }

    void UIPreviewPanel::drawToolbar( const UIThemeSubsystem& themes )
    {
        EditableAssetPath& documentPath = _model.getDocumentPath();
        const string       openPath     = documentPath.get();
        if ( EditorWidgets::drawEditableAssetPath( "##uipreviewdoc", documentPath, 320.0f * EditorThemeUtil::getDPIScale() ) )
        {
            // 칸의 경로는 문서 열기(포커스)로 넘기고, 받아들여 읽을 때(`loadDocument`) 미리볼 문서가 된다 — 미저장 확인에서 취소하면 칸이 열린 문서로 남는다.
            const string chosenPath = documentPath.get();
            (void)documentPath.commit( openPath );
            requestOpenDocument( chosenPath );
        }
        EditorSelfTestMarks::record( "uipreview.path" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "DocumentPathTip" ) );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "uipreview", SW_LOCKEY( "EditorUIPreview", "ReloadTip" ) );
        const bool bCanSave = canSaveDocument() && isDocumentDirty();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanSave == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "uipreview", SW_LOCKEY( "EdTip", "PreviewWriteBack" ) );
        }
        // 도구 줄이 패널보다 길면 오른쪽 콤보(언어)가 패널 밖에 놓여 누를 수 없다 — 들어가지 않으면 줄을 바꾼다.
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( 25.0f ) );
        EditorChrome::setNextItemWidthColumns( 25.0f );
        const UIResolutionPreset* pSelectedResolution = _model.findSelectedResolution();
        {
            const EditorMenuScope combo = EditorWidgets::beginCombo( "##uipreviewres", pSelectedResolution != nullptr ? pSelectedResolution->_name.c_str() : "-" );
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
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( 20.0f ) );
        EditorChrome::setNextItemWidthColumns( 20.0f );
        const hashed_string& chosenTheme = _model.getTheme();
        {
            const EditorMenuScope combo = EditorWidgets::beginCombo( "##uipreviewtheme", chosenTheme.empty() ? SW_LOCKEY( "EditorUIPreview", "GameTheme" ) : chosenTheme.c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "ThemeTip" ) );
            if ( combo.isOpen() )
            {
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorUIPreview", "GameTheme" ), chosenTheme.empty() } ) )
                    _model.setTheme( hashed_string{} );
                for ( const UIThemeDef& theme : themes.getCatalog()._listTheme )
                {
                    if ( EditorWidgets::drawSelectable( { theme._name.c_str(), theme._name == chosenTheme } ) )
                        _model.setTheme( theme._name );
                }
            }
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( UIPreviewPanelInternal::kLanguageComboColumns ) );
        drawLanguageCombo();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "UIScale" ) );
        EditorChrome::setNextItemWidthColumns( 19.0f );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##UIscale" ), &_model.editUIScale(), 0.5f, 2.0f, "%.2f" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "UIScaleTip" ) );
        ImGui::SameLine();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "TextScale" ) );
        EditorChrome::setNextItemWidthColumns( 19.0f );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Textscale" ), &_model.editTextScale(), 0.75f, 2.0f, "%.2f" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "TextScaleTip" ) );
        ImGui::SameLine();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "SafeZone" ) );
        EditorChrome::setNextItemWidthColumns( 19.0f );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Safezone" ), &_model.editSafeZone(), 0.0f, 0.1f, "%.3f" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "SafeZoneTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Rotate" ) ) );
        EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Rotate" ), &_model.editRotated() } );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "RotateTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "LayoutRects" ) ) );
        EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "LayoutRects" ), &_bShowLayout } );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorUIPreview", "LayoutRectsTip" ) );
    }

    void UIPreviewPanel::drawInteractionBar( UIScreen& screen )
    {
        bool bInteract = _model.isInteracting();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Interact" ), &bInteract } ) )
            _model.setInteracting( bInteract );
        EditorSelfTestMarks::record( "uipreview.interact" );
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
            fixed_string<constant::buffer::kMax32> id;
            formatstring( id.data(), id.capacity(), "##uipreviewnav%#", button._pMark );
            if ( EditorWidgets::drawButton( EditorButtonDesc::arrow( id.c_str(), button._dir ) ) )
                (void)_model.navigateFocus( screen, static_cast<uint32>( button._direction ) );
            EditorSelfTestMarks::recordFormat( "uipreview.nav.%#", button._pMark );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "MoveThePreviewFocusInThisDirection" ) );
            ImGui::SameLine();
        }
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Accept" ) } ) )
            _model.acceptFocus( screen );
        EditorSelfTestMarks::record( "uipreview.nav.accept" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PressTheFocusedWidgetUIAcceptIts" ) );
    }

    void UIPreviewPanel::drawAnimationBar( UIScreen& screen )
    {
        UIAnimationPlayer&         player        = screen.getAnimationPlayer();
        const vector<UIAnimation>& listAnimation = player.getAnimations();
        if ( listAnimation.empty() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorUIPreview", "NoAnimations" ) );
            return;
        }
        const hashed_string chosen = _model.syncAnimation( player );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( 16.0f );
        {
            const EditorMenuScope combo = EditorWidgets::beginCombo( "##uipreviewanimation", chosen.c_str() );
            EditorSelfTestMarks::record( "uipreview.animation" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "DocumentAnimationToPreviewThePreviewNever" ) );
            if ( combo.isOpen() )
            {
                for ( const UIAnimation& animation : listAnimation )
                {
                    if ( EditorWidgets::drawSelectable( { animation._name.c_str(), animation._name == chosen } ) )
                        _model.chooseAnimation( player, animation._name );
                    EditorSelfTestMarks::recordFormat( "uipreview.animation.%#", animation._name.c_str() );
                }
            }
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Play" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Play" ) } ) )
            _model.playAnimation( player );
        EditorSelfTestMarks::record( "uipreview.animation.play" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PlayTheChosenAnimationFromTheStart" ) );
        const utf8* pPauseLabel = _model.isAnimationPaused() ? SW_LOCKEY( "EdText", "Resume" ) : SW_LOCKEY( "EdButton", "Pause" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pPauseLabel ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.isAnimationActive( player ) == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( pPauseLabel, "uipreviewpause" ) } ) ) // 글이 Pause · Resume 으로 바뀌어도 같은 단추다
                _model.togglePauseAnimation( player );
        }
        EditorSelfTestMarks::record( "uipreview.animation.pause" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Stop" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Stop" ) } ) )
            _model.stopAnimation( player );
        EditorSelfTestMarks::record( "uipreview.animation.stop" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Loop" ) ) );
        EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Loop" ), &_model.editAnimationLoop() } );
        ImGui::SameLine();

        // 시간 막대 — 끌면 그 시각에서 멈춘 채 값을 보인다(이벤트는 보내지 않는다). 재생 중에는 지금 시각을 따라간다.
        float32    time{ 0.0f };
        float32    duration{ 0.0f };
        const bool bActive      = _model.readAnimationTime( player, time, duration );
        float32    scrubSeconds = time;
        EditorChrome::setNextItemWidthColumns( 29.0f );
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##uipreviewanimationtime" ), &scrubSeconds, 0.0f, MathUtil::max( duration, 0.001f ), "%.2f s" ) )
            _model.scrubAnimation( player, scrubSeconds );
        EditorSelfTestMarks::record( "uipreview.animationtime" );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", UIPreviewLogic::makeTimeLabel( bActive ? time : scrubSeconds, duration ).c_str() );
    }

    void UIPreviewPanel::acceptPaletteDrop( UIScreen& screen, Widget* pTarget )
    {
        // 붙지 않을 자리는 놓을 자리를 열지 않는다(R11) — 놓은 뒤 경고로 버리지 않는다.
        string typeName;
        if ( UIPreviewPanelInternal::peekPaletteType( typeName ) == false || _model.canAddWidget( screen.getTree(), hashed_string( typeName.c_str() ), pTarget ) == false )
            return;
        if ( UIPreviewPanelInternal::acceptPaletteType( typeName ) )
            (void)_model.addWidget( screen, hashed_string( typeName.c_str() ), pTarget ); // 위에서 거른 자리다
    }

    void UIPreviewPanel::drawPalette( UIScreen& screen )
    {
        _model.refreshPalette();
        Widget*    pSelected = screen.getTree().findWidgetByID( _model.getSelected() );
        const bool bCanAdd   = _model.getPaletteType().empty() == false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanAdd == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Add" ) } ) )
                (void)_model.addWidget( screen, _model.getPaletteType(), pSelected );
        }
        EditorSelfTestMarks::record( "uipreview.palette.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "AddTheChosenWidgetTypeIntoThe" ) );
        ImGui::SameLine();
        const bool bCanDelete = _model.canDeleteSelected( screen.getTree() );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanDelete == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Delete" ) } ) )
                (void)_model.deleteSelected( screen ); // 루트나 없는 선택은 못 지우고, 그때는 단추가 꺼져 있다
        }
        EditorSelfTestMarks::record( "uipreview.delete" );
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
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.canMoveSelected( screen.getTree(), button._delta ) == false );
                {
                    const EditorIDScope idScope( button._pMark );
                    if ( EditorWidgets::drawButton( EditorButtonDesc::arrow( "##uipreviewmove", button._dir ) ) )
                        _model.moveSelected( screen.getTree(), button._delta );
                }
            }
            EditorSelfTestMarks::recordFormat( "uipreview.%#", button._pMark );
            EditorWidgets::drawTooltip( button._pTip );
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth( -1.0f );
        (void)EditorWidgets::drawTextField( "##uipreviewpalettefilter", _paletteFilter );
        EditorSelfTestMarks::record( "uipreview.palette.filter" );

        const EditorListFilter paletteFilter{ string_view{ _paletteFilter } };
        const EditorChildScope childScope = EditorWidgets::beginChild( "##uipreviewpalettelist", ImVec2{ 0.0f, 0.0f }, ImGuiChildFlags_None );
        uint32                 shownCount{ 0 };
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
            EditorSelfTestMarks::recordFormat( "uipreview.palette.%#", pName );
            // 끌어서 트리 줄이나 이미지에 놓는다 — 놓는 쪽이 받는 패널을 고른다(`UIPreviewLogic::findDropContainer`). 페이로드는 {WidgetType, 타입 이름 id} 다.
            const EditorDragPayload payload{ EditorPayloadKind::WidgetType, EditorDragPayload::registerName( EditorPayloadKind::WidgetType, pName ) };
            (void)EditorInputGUI::beginDragSource( payload, pName ); // 끌기를 시작했는지는 쓰지 않는다
        }
        if ( shownCount == 0 && paletteFilter.isActive() )
            EditorWidgets::drawNoSearchResultHint( paletteFilter.getText() );
    }

    void UIPreviewPanel::drawSlotHandles( UIScreen& screen, const float2& drawSize, const float2& origin )
    {
        using Internal             = UIPreviewPanelInternal;
        Widget*    pWidget         = screen.getTree().findWidgetByID( _model.getSelected() );
        const bool bCannotEditSlot = pWidget == nullptr || UIPreviewLogic::canEditSlotByHandle( *pWidget ) == false || drawSize._x <= 0.0f || drawSize._y <= 0.0f;
        if ( bCannotEditSlot )
            return;
        const PropertyInfo* pSlotProp = UIPreviewLogic::findWidgetProperty( *pWidget, "_slot" );
        if ( pSlotProp == nullptr )
            return;
        const UIViewport& viewport = _model.getViewport();
        const UIRect      box      = UIPreviewLogic::mapUIToImage( pWidget->getGeometry().computeScreenBounds(), drawSize, viewport );
        const float32     half     = Internal::kHandleSize * EditorThemeUtil::getDPIScale() * 0.5f;
        struct HandleRow
        {
            UIPreviewSlotHandle _handle;
            const utf8*         _pMark;
        };
        static constexpr HandleRow kArrHandle[] = {
            {  UIPreviewSlotHandle::Move,   "move"},
            {  UIPreviewSlotHandle::Left,   "left"},
            {   UIPreviewSlotHandle::Top,    "top"},
            { UIPreviewSlotHandle::Right,  "right"},
            {UIPreviewSlotHandle::Bottom, "bottom"},
        };
        for ( const HandleRow& row : kArrHandle )
        {
            const float2 center = UIPreviewLogic::getSlotHandleCenter( row._handle, box );
            const ImVec2 corner{ origin._x + center._x - half, origin._y + center._y - half };
            ImGui::SetCursorScreenPos( corner );
            const EditorIDScope idScope( row._pMark );
            ImGui::InvisibleButton( "##handle", ImVec2{ half * 2.0f, half * 2.0f } );
            EditorSelfTestMarks::recordFormat( "uipreview.handle.%#", row._pMark );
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
                if ( UIPreviewLogic::applySlotDrag( slot, row._handle, UIPreviewLogic::mapImageToUI( EditorInputGUI::readPointer()._delta, drawSize, viewport ) ) )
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
        using Internal                = UIPreviewPanelInternal;
        WidgetTree& tree              = screen.getTree();
        Widget*     pWidget           = tree.findWidgetByID( _model.getSelected() );
        const bool  bCannotEditLayout = pWidget == nullptr || UIPreviewLogic::canEditLayoutByHandle( *pWidget ) == false || drawSize._x <= 0.0f || drawSize._y <= 0.0f;
        if ( bCannotEditLayout )
            return;
        const UIViewport& viewport = _model.getViewport();
        const UIRect      box      = UIPreviewLogic::mapUIToImage( pWidget->getGeometry().computeScreenBounds(), drawSize, viewport );
        const float32     half     = Internal::kHandleSize * EditorThemeUtil::getDPIScale() * 0.5f;
        const ImVec2      center{ origin._x + ( box._left + box._right ) * 0.5f, origin._y + ( box._top + box._bottom ) * 0.5f };
        const ImU32       color = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) );
        ImGui::SetCursorScreenPos( ImVec2{ center.x - half, center.y - half } );
        bool bDropped{};
        {
            const EditorIDScope idScope( "layouthandle" );
            ImGui::InvisibleButton( "##reorder", ImVec2{ half * 2.0f, half * 2.0f } );
            EditorSelfTestMarks::record( "uipreview.handle.reorder" );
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
            const string beforeText = UIPreviewLogic::formatWidgetProperty( _widget, _slotProp );
            _slot                   = _widget.getLayoutSlot();
            // 이름표는 행 앞 열에 — 칸에 보이는 이름표를 주면 오른쪽에 붙는다. 칸 id 는 표시 이름(pMark)마다 따로다.
            EditorWidgets::drawPropertyRowLabel( pLabel );
            bool bChanged{};
            {
                const EditorIDScope idScope( pMark );
                bChanged = draw( _slot, SW_WIDGET_ID( "##value" ) );
            }
            if ( bChanged )
                _widget.setLayoutSlot( _slot );
            EditorSelfTestMarks::recordFormat( "uipreview.slot.%#", pMark );
            _panel.finishSlotField( _widget, _slotProp, beforeText, bChanged, bImmediate );
        }

        void tooltip( const utf8* pTooltip ) const
        {
            if ( _bDrawn )
                EditorWidgets::drawTooltip( pTooltip );
        }

        /** @brief 열거값 하나를 콤보로 고릅니다. 고르면 @p inoutValue 를 바꾸고 true 입니다. */
        template <typename Enum>
        static bool comboEnum( EditorWidgetID id, Enum& inoutValue, const utf8* const* ppArrName, int32 count )
        {
            int32 index = static_cast<int32>( inoutValue );
            if ( EditorWidgets::combo( id, &index, ppArrName, count ) == false )
                return false;
            inoutValue = static_cast<Enum>( index );
            return true;
        }

        void drawPaddingAlignment()
        {
            static const utf8* const kArrAlignment[] = { "Fill", "Start", "Center", "End" };
            field( "padding", SW_LOCKEY( "EditorUIPreview", "SlotPadding" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat4( id, &s._padding._x, kDragSpeed ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotPaddingTip" ) );
            field( "halign", SW_LOCKEY( "EditorUIPreview", "SlotHorizontalAlignment" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return comboEnum( id, s._horizontalAlignment, kArrAlignment, 4 ); } );
            field( "valign", SW_LOCKEY( "EditorUIPreview", "SlotVerticalAlignment" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return comboEnum( id, s._verticalAlignment, kArrAlignment, 4 ); } );
        }

        void drawBoxSize()
        {
            static const utf8* const kArrSizeRule[] = { "Auto", "Fill" };
            field( "sizerule", SW_LOCKEY( "EditorUIPreview", "SlotSizeRule" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return comboEnum( id, s._sizeRule, kArrSizeRule, 2 ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotSizeRuleTip" ) );
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _slot._sizeRule != UISizeRule::Fill );
                field( "fillweight", SW_LOCKEY( "EditorUIPreview", "SlotFillWeight" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
                { return EditorWidgets::dragFloat( id, &s._fillWeight, 0.01f, 0.0f, 1000.0f ); } );
            }
        }

        void drawGrid()
        {
            field( "row", SW_LOCKEY( "EditorUIPreview", "SlotRow" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._row, 0.1f ); } );
            field( "column", SW_LOCKEY( "EditorUIPreview", "SlotColumn" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._column, 0.1f ); } );
            field( "rowspan", SW_LOCKEY( "EditorUIPreview", "SlotRowSpan" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._rowSpan, 0.1f, &kOneSpan ); } );
            field( "columnspan", SW_LOCKEY( "EditorUIPreview", "SlotColumnSpan" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_U16, &s._columnSpan, 0.1f, &kOneSpan ); } );
        }

        /** @brief 앵커 프리셋(UMG 의 앵커 드롭다운)입니다. 앵커만 바꾸고 위젯은 제자리에 둡니다. 지금 앵커와 맞는 프리셋이 없으면 빈 항목입니다. */
        void drawAnchorPreset()
        {
            field( "anchorpreset", SW_LOCKEY( "EditorUIPreview", "SlotAnchorPreset" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            {
                const utf8* const arrPresetName[] = {
                    SW_LOCKEY( "EditorUIPreview", "AnchorTopLeft" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorTopCenter" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorTopRight" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorCenterLeft" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorCenter" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorCenterRight" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorBottomLeft" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorBottomCenter" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorBottomRight" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorStretchHorizontal" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorStretchVertical" ),
                    SW_LOCKEY( "EditorUIPreview", "AnchorStretchAll" ),
                };
                constexpr int32 kPresetCount = static_cast<int32>( UIPreviewAnchorPreset::Count );
                static_assert( sizeof( arrPresetName ) / sizeof( arrPresetName[0] ) == static_cast<size_t>( kPresetCount ), "anchor preset name count" );
                const UIPreviewAnchorPreset current = UIPreviewLogic::findAnchorPreset( s );
                int32                       picked  = current == UIPreviewAnchorPreset::Count ? -1 : static_cast<int32>( current );
                if ( EditorWidgets::combo( id, &picked, arrPresetName, kPresetCount ) == false || picked < 0 )
                    return false;
                return UIPreviewLogic::applyAnchorPreset( s, static_cast<UIPreviewAnchorPreset>( picked ), UIPreviewLogic::makeParentLocalRect( _widget ), _widget.getParent()->getGeometry()._size );
            } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotAnchorPresetTip" ) );
        }

        void drawCanvas()
        {
            static const utf8* const kArrGrow[] = { "End", "Begin", "Both" };
            drawAnchorPreset();
            field( "anchormin", SW_LOCKEY( "EditorUIPreview", "SlotAnchorMin" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat2( id, &s._anchorMin._x, kAnchorSpeed, 0.0f, 1.0f ); } );
            field( "anchormax", SW_LOCKEY( "EditorUIPreview", "SlotAnchorMax" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat2( id, &s._anchorMax._x, kAnchorSpeed, 0.0f, 1.0f ); } );
            field( "offsetmin", SW_LOCKEY( "EditorUIPreview", "SlotOffsetMin" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat2( id, &s._offsetMin._x, kDragSpeed ); } );
            field( "offsetmax", SW_LOCKEY( "EditorUIPreview", "SlotOffsetMax" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat2( id, &s._offsetMax._x, kDragSpeed ); } );
            field( "autosize", SW_LOCKEY( "EditorUIPreview", "SlotAutoSize" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, id.c_str(), &s._bAutoSize } ); } );
            field( "growh", SW_LOCKEY( "EditorUIPreview", "SlotGrowHorizontal" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return comboEnum( id, s._growHorizontal, kArrGrow, 3 ); } );
            field( "growv", SW_LOCKEY( "EditorUIPreview", "SlotGrowVertical" ), true, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return comboEnum( id, s._growVertical, kArrGrow, 3 ); } );
            field( "zorder", SW_LOCKEY( "EditorUIPreview", "SlotZOrder" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragScalar( id, ImGuiDataType_S16, &s._zOrder, 0.1f ); } );
        }

        /** @brief 크기 덮어쓰기 · 최소 · 최대입니다. 모든 패널이 읽습니다(UMG 의 SizeBox 를 슬롯 필드로 옮긴 것). */
        void drawSizeOverrides()
        {
            field( "width", SW_LOCKEY( "EditorUIPreview", "SlotWidthOverride" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat( id, &s._widthOverride, kDragSpeed, 0.0f, 100000.0f ); } );
            field( "height", SW_LOCKEY( "EditorUIPreview", "SlotHeightOverride" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat( id, &s._heightOverride, kDragSpeed, 0.0f, 100000.0f ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotOverrideTip" ) );
            field( "minsize", SW_LOCKEY( "EditorUIPreview", "SlotMinSize" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat2( id, &s._minSize._x, kDragSpeed, 0.0f, 100000.0f ); } );
            field( "maxsize", SW_LOCKEY( "EditorUIPreview", "SlotMaxSize" ), false, [&]( WidgetLayoutSlot& s, EditorWidgetID id )
            { return EditorWidgets::dragFloat2( id, &s._maxSize._x, kDragSpeed, 0.0f, 100000.0f ); } );
            tooltip( SW_LOCKEY( "EditorUIPreview", "SlotMaxSizeTip" ) );
        }
    };

    void UIPreviewPanel::drawSlotSection( Widget& widget )
    {
        const UIPreviewSlotParams params = UIPreviewLogic::findSlotProperties( widget );
        if ( params._bSizeOverride == false )
            return; // 루트 — 부모가 없어 슬롯을 읽는 쪽이 없다
        const PropertyInfo* pSlotProp = UIPreviewLogic::findWidgetProperty( widget, "_slot" );
        if ( pSlotProp == nullptr )
            return;
        const TypeInfo*                         pParentType = widget.getParent()->getTypeInfo();
        fixed_string<constant::buffer::kMax256> header;
        formatstring( header.data(), header.capacity(), "%# (%#)###uipreviewslot", SW_LOCKEY( "EditorUIPreview", "SlotHeader" ), pParentType != nullptr ? pParentType->_name.c_str() : "Panel" );
        const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, header.c_str(), EditorTreeNodeFlags::DefaultOpen } );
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
        using Internal                            = UIPreviewPanelInternal;
        const vector<UIPreviewWidgetRow>& listRow = _model.getWidgetRows( screen.getTree() );
        const EditorListFilter            filter{ _treeFilter.c_str() };
        UIPreviewLogic::filterWidgetRows( listRow, filter, _listTreeRow );
        (void)EditorWidgets::drawFilterBar( "##uipreviewtreefilter", _treeFilter, nullptr, static_cast<uint32>( _listTreeRow.size() ), static_cast<uint32>( listRow.size() ), nullptr, "uipreview.tree.filter" );
        if ( _listTreeRow.empty() )
            EditorWidgets::drawNoSearchResultHint( filter.getText() );
        for ( const uint32 ordinal : _listTreeRow )
        {
            const UIPreviewWidgetRow& row = listRow[ordinal];
            const EditorIDScope       idScope( reinterpret_cast<const void*>( static_cast<uintptr_t>( row._widget.getKey() ) ) ); // 위젯 토큰 키 — 줄이 토큰을 들고 있어 유일하다
            const EditorChromeScope   indentScope = EditorChrome::beginIndent( Internal::kIndentPerLevel * static_cast<float32>( row._depth ) + 0.001f );
            if ( EditorWidgets::drawSelectable( { row._label.c_str(), row._widget == _model.getSelected() } ) )
                _model.select( row._widget, ordinal );
            if ( EditorSelfTestMarks::isEnabled() )
            {
                EditorSelfTestMarks::recordFormat( "uipreview.row.%#", ordinal );
                const Widget* pWidget = screen.getTree().findWidgetByID( row._widget );
                if ( pWidget != nullptr && pWidget->getName().empty() == false )
                    EditorSelfTestMarks::recordFormat( "uipreview.widget.%#", pWidget->getName().c_str() );
            }
            acceptPaletteDrop( screen, screen.getTree().findWidgetByID( row._widget ) ); // 팔레트 항목을 이 줄에 놓는다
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
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &UIPreviewPanel::onPropertyEdited, this );
        _grid.drawProperties( target, nullptr, vector<hashed_string>{} );
    }

    void UIPreviewPanel::feedPointer( UIScreen& screen, const float2& drawSize, const float2& origin, bool bHovered )
    {
        // 에디터 포인터를 UI 단위로 옮겨 모델에 넘긴다 — 모델은 에디터 입력을 모른다. 버튼 순서는 `UIPreviewPointerInput` 의 것(왼쪽 · 오른쪽 · 가운데)이다.
        static constexpr EditorMouseButton kArrButton[UIPreviewPointerInput::kButtonCount] = { EditorMouseButton::Left, EditorMouseButton::Right, EditorMouseButton::Middle };
        const EditorPointerState           pointer                                         = EditorInputGUI::readPointer();
        UIPreviewPointerInput              input{};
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
        using Internal                    = UIPreviewPanelInternal;
        const EditorChildScope childScope = EditorWidgets::beginChild( "##uipreviewimage", ImVec2{ 0.0f, 0.0f }, ImGuiChildFlags_Borders );
        const UIViewport&      viewport   = _model.getViewport();
        const bool             bInteract  = _model.isInteracting();
        const Widget*          pSelected  = screen.getTree().findWidgetByID( _model.getSelected() );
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
            formatstring( width.data(), width.capacity(), "%#", Fmt( static_cast<float64>( viewport._size._x ), Format().precision( 0 ) ) );
            formatstring( height.data(), height.capacity(), "%#", Fmt( static_cast<float64>( viewport._size._y ), Format().precision( 0 ) ) );
            formatstring( scale.data(), scale.capacity(), "%#", Fmt( static_cast<float64>( viewport._uiScale ), Format().precision( 2 ) ) );
            const string hint = SW_LOCKEYFORMAT( "EditorUIPreview", "SelectWidgetHint",
                                                 TextArgumentList().addText( "width", width.c_str() ).addText( "height", height.c_str() ).addText( "scale", scale.c_str() ) );
            ImGui::TextDisabled( "%s", hint.c_str() );
        }
        if ( _pTextureID == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorUIPreview", "WaitingForTexture" ) );
            return;
        }
        const ImVec2 avail    = ImGui::GetContentRegionAvail();
        const float2 drawSize = UIPreviewLogic::fitImage( viewport._physicalSize, float2{ avail.x, avail.y } );
        const ImVec2 cursor   = ImGui::GetCursorScreenPos();
        const float2 origin{ cursor.x, cursor.y };
        ImGui::Image( reinterpret_cast<ImTextureID>( _pTextureID ), ImVec2{ drawSize._x, drawSize._y } );
        const bool bImageHovered = ImGui::IsItemHovered();
        EditorSelfTestMarks::record( "uipreview.image" );
        string draggedType;
        if ( bInteract == false && Internal::peekPaletteType( draggedType ) )
        {
            // 팔레트 항목을 이미지 위에 놓는다 — 놓은 점 아래 위젯이 받는 쪽을 정한다(패널이면 그 안, 아니면 그 뒤). 붙지 않을 자리면 놓을 자리를 열지 않는다(R11).
            const float2        mouse    = EditorInputGUI::readPointer()._position;
            const float2        point    = UIPreviewLogic::mapImageToUI( float2{ mouse._x - origin._x, mouse._y - origin._y }, drawSize, viewport );
            Widget* const       pTarget  = screen.getTree().findWidgetByID( UIPreviewLogic::findWidgetAt( screen.getTree(), point ) );
            const hashed_string typeName = hashed_string( draggedType.c_str() );
            string              droppedType;
            if ( _model.canAddWidget( screen.getTree(), typeName, pTarget ) && Internal::acceptPaletteType( droppedType ) )
                (void)_model.addWidget( screen, typeName, pTarget ); // 위에서 거른 자리다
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
        if ( _bShowLayout )
        {
            UIPreviewLogic::collectVisibleBounds( screen.getTree(), _listLayoutRect );
            for ( const UIRect& bounds : _listLayoutRect )
            {
                drawBox( UIPreviewLogic::mapUIToImage( bounds, drawSize, viewport ), EditorColorUtil::toImU32( Internal::getLayoutColor() ), 1.0f );
            }
        }
        if ( pSelected != nullptr )
            drawBox( UIPreviewLogic::mapUIToImage( pSelected->getGeometry().computeScreenBounds(), drawSize, viewport ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ), 2.0f );
        UIRect safeZone{};
        if ( UIPreviewLogic::findSafeZoneRect( viewport, safeZone ) )
            drawBox( UIPreviewLogic::mapUIToImage( safeZone, drawSize, viewport ), EditorColorUtil::toImU32( Internal::getSafeZoneColor() ), 1.0f );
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
        using Internal = UIPreviewPanelInternal;
        updateFocusedDocument();
        ensureDocumentLoaded();
        if ( UIPreviewViewModel::isUIRunning() == false ) // UI 시스템은 ViewModel 이 찾는다
        {
            _model.resetWatchValues();
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorUIPreview", "UINotRunning" ) );
            return;
        }
        drawToolbar( UIPreviewViewModel::getThemeController() );
        UIOffscreenScreensSubsystem& offscreen = UIPreviewViewModel::getOffscreenScreens();
        _model.syncPreview( offscreen ); // 렌더 텍스처를 바꾸면 그 전에 releaseTexture 를 부른다
        _model.syncLanguage( offscreen );
        syncTexture();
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
            const EditorChildScope leftScope     = EditorWidgets::beginChild( "##uipreviewleft", EditorChrome::measureTextExtent( EditorTextExtent::ofText( Internal::kLeftColumns, 0.0f ) ), ImGuiChildFlags_None );
            const float32          treeHeight    = ImGui::GetContentRegionAvail().y * Internal::kTreeRatio;
            const float32          paletteHeight = ImGui::GetContentRegionAvail().y * Internal::kPaletteRatio;
            {
                const EditorChildScope childScope = EditorWidgets::beginChild( "##uipreviewtree", ImVec2{ 0.0f, treeHeight }, ImGuiChildFlags_Borders );
                drawWidgetList( *pScreen );
            }
            {
                const EditorChildScope childScope = EditorWidgets::beginChild( "##uipreviewpalette", ImVec2{ 0.0f, paletteHeight }, ImGuiChildFlags_Borders );
                drawPalette( *pScreen );
            }
            {
                const EditorChildScope childScope = EditorWidgets::beginChild( "##uipreviewinspector", ImVec2{ 0.0f, 0.0f }, ImGuiChildFlags_Borders );
                drawInspector( *pScreen );
            }
        }
        ImGui::SameLine();
        drawImage( *pScreen );
        _model.updateWatchValues( pScreen, isDocumentDirty(), _pTextureID != nullptr );
    }
} // namespace sw::editor
