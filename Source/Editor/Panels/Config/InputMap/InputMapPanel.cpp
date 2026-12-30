#include "pch.h"

#include "Editor/Panels/Config/InputMap/InputMapPanel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/Backend/ImGuiKeyForward.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Viewport/Model/ViewportInputOverlayState.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( InputMapPanel, InputMapPanel::kPanelID, EditorPanelCategory::Tool, InputMap );

    namespace
    {
        /** @brief 이 TU 전용 도우미 모음입니다. 유니티 빌드에서 이름이 충돌하지 않도록 TU 이름을 붙입니다. */
        struct InputMapPanelInternal
        {
            static constexpr float32  kListWidthRatio        = 0.42f;                            ///< 액션 목록이 패널 폭에서 차지하는 비
            static constexpr float32  kListMinColumns        = 27.0f;                            ///< 글자 칸 · 줄 수
            static constexpr Duration kMinTriggerTime        = Duration::fromMilliseconds( 10 ); ///< 길게 누름 · 탭 판정 시간 칸의 범위(초)
            static constexpr Duration kMaxTriggerTime        = Duration::fromSeconds( 10 );
            static constexpr float32  kValueTypeComboColumns = 16.0f;
            static constexpr float32  kPriorityInputColumns  = 8.0f;
            static constexpr float32  kKeyGridColumns        = 60.0f;
            static constexpr float32  kKeyGridLines          = 11.0f;
            static constexpr float32  kKeyButtonColumns      = 11.0f;
            static constexpr float32  kKeyButtonLines        = 1.25f;
            static constexpr float32  kCancelButtonColumns   = 16.0f;
            static constexpr float32  kTriggerBarColumns     = 20.0f;
            static constexpr float32  kTriggerBarLines       = 0.75f;
            static constexpr float32  kMotorSliderColumns    = 16.0f;
            static constexpr float32  kStickPlotLines        = 3.5f;
            static constexpr float32  kPlotLines             = 3.0f;
            static constexpr float32  kMouseDeltaPlotRange   = 100.0f; ///< 마우스 이동량 그래프의 세로 범위(±)
            static constexpr float32  kInjectKeyComboColumns = 20.0f;
            static constexpr float32  kMinOverlayOpacity     = 0.1f;
            static constexpr Duration kTestComboWindow       = Duration::fromSeconds( 0.8 );
            static constexpr Duration kTestVibrationDuration = Duration::fromSeconds( 0.3 );

            static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 128.0f, 34.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr EditorPx         kStickRadius{ 50.0f };
            static constexpr EditorPx         kStickDotRadius{ 6.0f };
            /** @brief 마우스 모니터 두 줄이 같이 쓰는 둘째 · 셋째 열의 시작(글자 칸 수)입니다. */
            static constexpr float32 kMouseSecondColumn = 28.0f;
            static constexpr float32 kMouseThirdColumn  = 50.0f;
            /** @brief 이름 칸의 글자 칸 수입니다. */
            static constexpr float32 kNameFieldColumns    = 28.0f;
            static constexpr float32 kPatternFieldColumns = 21.0f;
            static constexpr float32 kReplayFileColumns   = 37.0f;
            /** @brief 레이어 표의 Active · Priority 열과 Stack Status 열 폭입니다. */
            static constexpr EditorPx kLayerFlagColumnWidth{ 60.0f };
            static constexpr EditorPx kLayerStatusColumnWidth{ 110.0f };

            /** @brief 새 행을 열고 첫 열에 이름을 쓴 뒤 둘째 열로 이동합니다. 액션과 레이어 테이블의 행 머리입니다. */
            static void beginNamedRow( const hashed_string& name )
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( name.c_str() );
                ImGui::TableNextColumn();
            }
        };
    } // namespace

    InputMapPanel::InputMapPanel()
        : EditorDocumentPanel( EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnOpen, InputMapPanelInternal::kInitialSize ) // 닫힌 채 시작하고(기반이 닫힌 채 만든다 — 열린 채면 떠 있는 창이 화면 가운데를 덮는다), 열면 포커스가 없어도 처음 문서를 읽는다
        , _document{ getDocumentEditRecorder() }
        , _newActionName{ "" }
        , _newLayerName{ "" }
        , _listVisibleAction{}
        , _listActionConflictView{}
        , _replayTimeline{}
        , _testComboPattern{ "236P" }
        , _testVibrationLeft{ 0.5f }
        , _testVibrationRight{ 0.5f }
        , _virtualStick{}
        , _actionFilter{}
        , _newActionValueType{ InputActionValueType::Boolean }
        , _newLayerPriority{ 0 }
        , _keyToInject{ 1 }
        , _bSelectFirstTab{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    void InputMapPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        _document.update( ImGui::GetIO().DeltaTime );

        // 탭은 셋이다. 편집(Mappings), 들여다보기(Debug), 녹화와 주입(Replay & Inject)이다. 언리얼의 Enhanced Input 은 액션, 매핑, 트리거를 한 화면에서 편집한다.
        if ( const EditorWidgets::ScopedTab tabBar = EditorWidgets::beginTabBar( "InputEditorTabs" ) )
        {
            const ImGuiTabItemFlags mappingsFlags = _bSelectFirstTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            _bSelectFirstTab                      = SW_FALSE;
            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Mappings" ), mappingsFlags ) )
                drawMappingsTab();
            {
                const EditorWidgets::ScopedTab debugTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Debug" ) );
                EditorAutomationTags::record( "inputMap.tab.debug" );
                if ( debugTab )
                    drawDebugTab();
            }
            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "ReplayInject" ) ) )
            {
                drawInputReplayTab();
                ImGui::Separator();
                drawInputSimulatorTab();
            }
        }
        drawCaptureModal();
    }

    void InputMapPanel::onPanelCollapsed()
    {
        _document.update( ImGui::GetIO().DeltaTime );
    }

    void InputMapPanel::drawMappingsTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "InputMap" ) );
        ImGui::SameLine();
        // 맵 고르기는 문서 패널의 열기 줄이다. 고른 맵은 포커스로 넘어가 미저장 확인을 거친 뒤 읽히고, 열린 경로는 기반 하나가 든다.
        drawDocumentOpenBar( "inputMap" );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "inputMap", SW_LOCKEY( "EditorInputMap", "ReloadTip" ) );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "inputMap", SW_LOCKEY( "EditorInputMap", "SaveTip" ) );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "RevertAllToDefault" ), SW_LOCKEY( "EditorInputMap", "RevertAllTip" ) ) ) )
            _document.resetAllBindingsToDefault();
        if ( isDocumentDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textWarning( SW_LOCKEY( "EditorInputMap", "UnsavedChanges" ) );
        }
        _document.refreshConflicts();
        const vector<InputMapViewModel::Conflict>& listConflict = _document.getConflicts();
        if ( listConflict.empty() == false )
        {
            ImGui::SameLine();
            const string conflictText = SW_LOCKEYFORMAT( "EditorInputMap", "ConflictCount",
                                                         TextArgumentList().addInteger( "count", static_cast<int64>( listConflict.size() ) ) );
            EditorThemeUtil::textError( conflictText.c_str() );
        }
        drawSourceFiles();
        ImGui::Separator();

        const float32 availWidth = ImGui::GetContentRegionAvail().x;
        const float32 listWidth  = MathUtil::max( availWidth * InputMapPanelInternal::kListWidthRatio, EditorChrome::measureTextExtent( EditorTextExtent::ofText( InputMapPanelInternal::kListMinColumns, 0.0f ) ).x );
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "InputMapLeft", EditorSize{ EditorWidth::measured( listWidth ), EditorHeight::inherit() }, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX ) )
        {
            drawActionList();
            drawLayerList();
            drawAddActionSection();
        }
        ImGui::SameLine();
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "InputMapRight", EditorSize::inherit(), ImGuiChildFlags_Borders ) )
            drawActionDetails();
    }

    void InputMapPanel::drawSourceFiles()
    {
        const InputMap& inputMap = _document.getInputMap();
        if ( InputMapViewModel::isSourceListPath( getLoadedAssetPath() ) == false || inputMap.getDef().getSourceCount() == 0 )
            return;
        const ScopedEditorTreeNode openHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EditorInputMap", "BundleFiles" ) } );
        const bool                 bOpen      = openHeader.isOpen();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "BundleFilesTip" ) );
        if ( bOpen == false )
            return;
        for ( uint32 sourceIndex = 0; sourceIndex < inputMap.getDef().getSourceCount(); ++sourceIndex )
        {
            ImGui::TextUnformatted( inputMap.getDef().getSourceAssetPath( sourceIndex ).c_str() );
        }
    }

    void InputMapPanel::drawActionList()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Actions" ) );
        EditorWidgets::drawSearchField( "##inputMapActionFilter", _actionFilter, SW_LOCKEY( "EditorInputMap", "FilterActionsHint" ), EditorWidth::fill(), true, "inputMap.filter" );
        const EditorListFilter filter{ _actionFilter.view() };
        const InputMap&        inputMap = _document.getInputMap();
        _document.collectVisibleActions( filter, _listVisibleAction );
        if ( _listVisibleAction.empty() )
        {
            if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorInputMap", "NoActionsHint" ) );
        }
        // 액션은 수백 개가 될 수 있다 — 보이는 줄만 글리프를 찾는다(`EditorVirtualList`).
        EditorVirtualList virtualList( static_cast<int32>( _listVisibleAction.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const hashed_string& actionName = _listVisibleAction[static_cast<size_t>( rowIndex )];
                const bool           bConflict  = InputMapViewModel::Conflict::hasConflict( _document.getConflicts(), actionName );
                const bool           bDown      = inputMap.isActionDown( actionName );
                const ScopedEditorID idScope( actionName.c_str() );
                {
                    ScopedEditorStyle textColor;
                    if ( bConflict )
                        textColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) } );
                    if ( EditorWidgets::drawSelectable( { actionName.c_str(), _document.getSelectedAction() == actionName.view() } ) )
                        _document.selectAction( actionName.view() );
                }
                EditorAutomationTags::recordFormat( "inputMap.action.%#", actionName.c_str() );
                if ( bConflict )
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "ActionConflictTip" ) );
                // 키 글리프는 오른쪽 끝에 맞춘다 — 고정 폭으로 비워 두면 "[ LeftControl+... ]" 같은 긴 글리프가 잘린다.
                const utf8* pGlyphText = bDown ? "DOWN" : _document.getOrCreateActionGlyph( actionName, _document.getActiveGlyphStyle() ).c_str();
                ImGui::SameLine( MathUtil::max( ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize( pGlyphText ).x - ImGui::GetStyle().ItemSpacing.x, 0.0f ) );
                if ( bDown )
                    EditorThemeUtil::textSuccess( pGlyphText );
                else
                    ImGui::TextDisabled( "%s", pGlyphText );
            }
        }
    }

    void InputMapPanel::drawActionDetails()
    {
        const string& selectedAction = _document.getSelectedAction();
        if ( selectedAction.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorInputMap", "SelectActionHint" ) );
            return;
        }
        const InputMap&     inputMap = _document.getInputMap();
        const hashed_string action( selectedAction.c_str() );
        ImGui::SeparatorText( selectedAction.c_str() );
        // 묶음을 고칠 때는 저장이 어느 파일로 가는지 보인다 — 공통 맵을 고치면 모든 미니게임이 바뀐다.
        if ( InputMapViewModel::isSourceListPath( getLoadedAssetPath() ) )
        {
            const string sourceText = _document.describeActionSource( action );
            ImGui::TextDisabled( "%s", sourceText.c_str() );
        }
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "StateHoldS", TextArgumentList().addText( "phase", _document.describeActionState( action ) ).addDecimal( "holdSeconds", static_cast<float64>( inputMap.getActionHeldSeconds( action ) ), 2 ) ).c_str() );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdLabel", "ResetToDefault" ), SW_LOCKEY( "EditorInputMap", "ResetActionTip" ) ) ) )
            (void)_document.resetActionToDefault( action );
        const bool bDeleteAction = EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EditorInputMap", "DeleteAction" ), SW_LOCKEY( "EditorInputMap", "DeleteActionTip" ) ) );

        // 바인딩마다 키(글리프), 레이어, 발화 규칙(트리거), 다시 잡기 · 지우기 버튼을 둔다.
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Bindings" ) );
        const uint32 bindingCount = inputMap.getDef().getBindingCount( action );
        int32        removeIndex  = constant::InvalidIndex::kInt32;
        for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
        {
            const ActionBinding* pBinding = inputMap.getDef().getBinding( action, bindIndex );
            if ( pBinding == nullptr )
                continue;
            const ScopedEditorID idScope( static_cast<int32>( bindIndex ) );
            if ( drawBindingRow( action, bindIndex, *pBinding ) )
                removeIndex = static_cast<int32>( bindIndex );
        }
        const hashed_string newBindingLayer = _document.findNewBindingLayer( action );
        if ( bindingCount == 0 )
        {
            // 바인딩이 없는 액션은 새 바인딩의 레이어를 사용자가 고른다. 맵이 정하는 기본 레이어는 없다.
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "NoBindings" ) );
            if ( const optional<hashed_string> picked = drawLayerCombo( "##newBindingLayer", newBindingLayer ) )
                _document.selectNewBindingLayer( *picked );
            ImGui::SameLine();
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( newBindingLayer.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorInputMap", "AddBinding" ) } ) )
                _document.beginNewBindingCapture();
        }
        EditorAutomationTags::record( "inputMap.addBinding" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "AddBindingTip" ) );

        drawActionConflicts( action );
        drawPromptGlyphs( action );

        // 그리는 동안 바인딩 목록과 고른 액션(`selectedAction` 은 그 참조다)을 건드리지 않는다.
        if ( removeIndex >= 0 )
            (void)_document.removeBinding( action, static_cast<uint32>( removeIndex ) );
        if ( bDeleteAction )
            (void)_document.deleteAction( action );
    }

    bool InputMapPanel::drawBindingRow( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding )
    {
        const float32   rightEdgeX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x; // 이 줄이 그릴 수 있는 오른쪽 끝(화면 좌표)
        InputKey        slot{};
        const InputMap& inputMap    = _document.getInputMap();
        const bool      bRebindable = inputMap.getDef().tryGetRebindSlot( action, bindIndex, slot );
        ImGui::Text( "%u  %s", bindIndex, _document.describeBinding( action, bindIndex ).c_str() );
        ImGui::SameLine( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "InputMapLayerColumnEm" ) ) );
        if ( const optional<hashed_string> picked = drawLayerCombo( "##layer", inputMap.getDef().findBindingLayer( action, bindIndex ) ) )
            (void)_document.setBindingLayer( action, bindIndex, *picked );
        const bool bTriggerProperties = InputMapViewModel::canSaveTriggerProperties( binding._type ); // 파일에 남지 않는 칸은 보이지 않는다
        if ( bTriggerProperties )
        {
            ImGui::SameLine( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) ) );
            drawTriggerCombo( action, bindIndex );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bRebindable == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Rebind" ) } ) )
                _document.beginKeyCapture( bindIndex );
        }
        if ( bRebindable == false )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NotRebindableTip" ) );
        else
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RebindTip" ) );
        const bool bRemove = EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Remove" ), SW_LOCKEY( "EditorInputMap", "RemoveBindingTip" ) ) );
        if ( bTriggerProperties )
            drawTriggerParams( action, bindIndex, binding, rightEdgeX );
        return bRemove;
    }

    optional<hashed_string> InputMapPanel::drawLayerCombo( const utf8* pID, const hashed_string& current )
    {
        // 레이어 열과 다음 열 사이를 채운다. 다음 열 앞에 한 칸을 띄운다.
        EditorWidth::measured( ImGui::GetFontSize() * ( SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) - SW_THEME_METRIC( "Layout", "InputMapLayerColumnEm" ) - 0.5f ) ).applyToNextItem();
        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( pID, current.c_str() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "BindingLayerTip" ) );
        if ( combo.isOpen() == false )
            return nullopt;
        optional<hashed_string> picked;
        for ( const LayerDef& layer : _document.getInputMap().getDef().getLayers() )
        {
            if ( EditorWidgets::drawSelectable( { layer._name.c_str(), layer._name == current } ) && layer._name != current )
                picked = layer._name;
        }
        return picked;
    }

    void InputMapPanel::drawTriggerCombo( const hashed_string& action, uint32 bindIndex )
    {
        // 가장 긴 트리거 이름(HoldThreshold · HoldAndRelease)이 잘리지 않을 만큼 — 고정 8 em 이면 "HoldThresho" 로 끊긴다.
        EditorWidth::measured( ImGui::CalcTextSize( "HoldAndRelease" ).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f ).applyToNextItem();
        const InputMap&                 inputMap = _document.getInputMap();
        const ActionTrigger             trigger  = inputMap.getDef().getBindingTrigger( action, bindIndex );
        const utf8*                     pCurrent = EnumNameCache::getEnumName( trigger );
        const EditorWidgets::ScopedMenu combo    = EditorWidgets::beginCombo( "##trigger", pCurrent != nullptr ? pCurrent : "?" );
        EditorAutomationTags::recordFormat( "inputMap.binding.%#.trigger", static_cast<uint64>( bindIndex ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "TriggerTip" ) );
        if ( combo.isOpen() == false )
            return;
        for ( uint32 option = 0; option < kEnumCount<ActionTrigger>; ++option )
        {
            const ActionTrigger value = static_cast<ActionTrigger>( option );
            if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( value ), value == trigger } ) )
                (void)_document.setBindingTrigger( action, bindIndex, value );
            EditorAutomationTags::recordFormat( "inputMap.trigger.%#", static_cast<uint64>( option ) );
        }
    }

    void InputMapPanel::drawTriggerParams( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding, float32 rightEdgeX )
    {
        // 바인딩마다 발화 시간(초)과 값 부호 뒤집기. 시간을 쓰지 않는 트리거(Pressed 등)면 시간 필드는 숨긴다.
        const float32 effectiveTime = InputMapViewModel::getEffectiveTriggerTime( binding );
        const bool    bUsesTime     = effectiveTime > 0.0f;
        const bool    bUsesTaps     = binding._trigger == ActionTrigger::MultiTap;
        // 시간 · 횟수 필드가 필요하거나 Negate 가 남은 폭에 안 들어가면 패널 오른쪽 밖으로 잘린다 — 콤보와 같은 열 위치에서 시작하는 다음 줄로 내린다.
        const float32 negateWidth       = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize( "Negate" ).x;
        const bool    bNegateFits       = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + negateWidth <= rightEdgeX;
        bool          bLineStart        = false;
        const bool    bWrapToSecondLine = bUsesTime || bUsesTaps || bNegateFits == false;
        if ( bWrapToSecondLine )
        {
            ImGui::SetCursorPosX( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) ) );
            bLineStart = true;
        }
        if ( bUsesTime )
        {
            float32 editTime = effectiveTime;
            if ( bLineStart == false )
                ImGui::SameLine();
            bLineStart = false;
            EditorWidth::em( SW_THEME_METRIC( "Layout", "FieldNumberEm" ) ).applyToNextItem();
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##time" ), &editTime, EditorWidgets::kFineDragSpeed, InputMapPanelInternal::kMinTriggerTime.toSecondsFloat32(), InputMapPanelInternal::kMaxTriggerTime.toSecondsFloat32(), "%.2f s" ) )
                (void)_document.setBindingTriggerTime( action, bindIndex, Duration::fromSeconds( editTime ) );
        }
        // MultiTap 만 누름 횟수를 고른다(2 이상).
        if ( bUsesTaps )
        {
            int32 editTaps = static_cast<int32>( binding._tapCount );
            if ( bLineStart == false )
                ImGui::SameLine();
            bLineStart = false;
            EditorWidth::em( SW_THEME_METRIC( "Layout", "FieldTinyEm" ) ).applyToNextItem();
            if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##taps" ), &editTaps, EditorWidgets::kDefaultDragSpeed, 2, 9, "%d taps" ) )
                (void)_document.setBindingTapCount( action, bindIndex, static_cast<uint8>( MathUtil::clamp( editTaps, 2, 9 ) ) );
        }
        bool bNegate = binding._bNegate;
        if ( bLineStart == false )
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Negate" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Negate" ), &bNegate } ) )
            (void)_document.setBindingNegate( action, bindIndex, bNegate );
    }

    void InputMapPanel::drawActionConflicts( const hashed_string& action )
    {
        // 충돌은 같은 레이어에서 한 입력에 함께 발화하는 다른 액션이다. 이쪽을 다시 잡거나 저쪽 바인딩을 지운다.
        InputMapViewModel::Conflict::collectForAction( _document.getConflicts(), action, _listActionConflictView );
        if ( _listActionConflictView.empty() )
            return;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Conflicts" ) );
        for ( size_t index = 0; index < _listActionConflictView.size(); ++index )
        {
            const InputMapConflictView&             view = _listActionConflictView[index];
            const ScopedEditorID                    idScope( static_cast<int32>( index ) );
            fixed_string<constant::buffer::kMax256> conflictText;
            formatstring( conflictText, "%# on %# (layer %#)", InputGlyphResolver::makeSlotGlyph( view._slot, InputGlyphStyle::KeyboardMouse ).c_str(),
                          view._otherAction.c_str(), view._layer.c_str() );
            EditorThemeUtil::textError( conflictText.c_str() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdText", "RebindThis" ), SW_LOCKEY( "EditorInputMap", "RebindThisTip" ) ) ) )
                _document.beginKeyCapture( view._bindIndex );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdText", "UnbindOther" ), SW_LOCKEY( "EditorInputMap", "UnbindOtherTip" ) ) ) )
                (void)_document.removeBinding( view._otherAction, view._otherBindIndex ); // 한 프레임에 눌리는 단추는 하나다. 번호가 당겨진 충돌 표는 다음 프레임에 다시 모은다
        }
    }

    void InputMapPanel::drawPromptGlyphs( const hashed_string& action )
    {
        // 플랫폼 글리프는 화면에 표시할 버튼 아이콘이다. 언리얼 CommonUI 의 입력 표시에 해당한다.
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "PromptGlyphs" ) );
        // 이름은 열거 표시 이름이다(`InputMapViewModel` 의 글리프 고르기와 같은 글).
        static constexpr InputGlyphStyle kArrStyle[] = { InputGlyphStyle::KeyboardMouse, InputGlyphStyle::GamepadXbox, InputGlyphStyle::GamepadPlayStation, InputGlyphStyle::GamepadSwitch };
        float32                          nameWidth   = 0.0f;
        for ( const InputGlyphStyle style : kArrStyle )
        {
            nameWidth = MathUtil::max( nameWidth, ImGui::CalcTextSize( LocalizedText::findEnum( style ) ).x );
        }
        for ( const InputGlyphStyle style : kArrStyle )
        {
            ImGui::TextDisabled( "%s", LocalizedText::findEnum( style ) );
            ImGui::SameLine( nameWidth + ImGui::GetStyle().ItemSpacing.x * 2.0f ); // 가장 긴 이름 뒤에 맞춘다(고정 폭이면 글꼴에 따라 겹친다)
            ImGui::TextUnformatted( _document.getOrCreateActionGlyph( action, style ).c_str() );
        }
    }

    void InputMapPanel::drawDebugTab()
    {
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "Devices" ), EditorTreeNodeFlags::DefaultOpen } ) )
            drawDeviceMonitorTab();
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "Graphs" ) } ) )
            drawInputGraphTab();
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "ViewportHUD" ) } ) )
            drawViewportOverlayTab();
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "CommandPatternTester" ) } ) )
            drawCommandPatternTester();
    }

    void InputMapPanel::drawCommandPatternTester()
    {
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "PatternNumpadNotation" ), "Pattern (numpad notation)" ), _testComboPattern, EditorWidth::columns( InputMapPanelInternal::kPatternFieldColumns ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PatternTip" ) );
        ImGui::SameLine();
        if ( _document.getInputMap().getActionBuffer().wasCommandPatternTriggered( sw::hashed_string( _testComboPattern.c_str() ), InputMapPanelInternal::kTestComboWindow ) )
            EditorThemeUtil::textSuccess( "MATCHED" );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "WaitingForInput" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "PatternExample" ) );
    }

    void InputMapPanel::drawLayerList()
    {
        const InputMap& inputMap = _document.getInputMap();

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "InputLayers" ) } ) )
        {
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "LayerTable",
                                                                                  {
                                                                                      { "Layer Name", ImGuiTableColumnFlags_WidthStretch },
                                                                                      EditorWidgets::TableColumn::fixed( "Active", EditorWidth::px( InputMapPanelInternal::kLayerFlagColumnWidth ) ),
                                                                                      EditorWidgets::TableColumn::fixed( "Priority", EditorWidth::px( InputMapPanelInternal::kLayerFlagColumnWidth ) ),
                                                                                      EditorWidgets::TableColumn::fixed( "Stack Status", EditorWidth::px( InputMapPanelInternal::kLayerStatusColumnWidth ) ),
            },
                                                                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg ) )
            {
                for ( const LayerDef& layer : inputMap.getDef().getLayers() )
                {
                    const hashed_string& layerName = layer._name;
                    InputMapPanelInternal::beginNamedRow( layerName );
                    bool bEnabled{};
                    {
                        const ScopedEditorID idScope( layerName.c_str() );
                        bEnabled = inputMap.isLayerEnabled( layerName );
                        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##Enabled", &bEnabled } ) )
                            _document.setLayerEnabled( sw::hashed_string( layerName.view() ), bEnabled );
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "LayerEnabledTip" ) );
                    }

                    ImGui::TableNextColumn();
                    ImGui::Text( "%d", layer._priority );

                    ImGui::TableNextColumn();
                    if ( inputMap.getLayerStack().getTopLayer() == layerName.view() )
                        EditorThemeUtil::textSuccess( "Top (Active)" );
                    else if ( bEnabled )
                        ImGui::Text( "Active" );
                    else
                        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "Disabled" ) );
                }
            }
        }
    }

    void InputMapPanel::drawAddActionSection()
    {
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "AddNewActionLayer" ) } ) )
        {
            EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "NewActionName" ), "New Action Name" ), _newActionName, EditorWidth::columns( InputMapPanelInternal::kNameFieldColumns ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NewActionNameTip" ) );

            ImGui::SameLine();
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Type" ) );
            EditorChrome::setNextItemWidthColumns( InputMapPanelInternal::kValueTypeComboColumns );
            (void)EditorWidgets::comboEnum( SW_WIDGET_ID( "##Type" ), _newActionValueType );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NewActionTypeTip" ) );

            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.canCreateAction( _newActionName ) == false ); // 빈 이름 · 있는 이름은 만들 수 없다 — 눌러도 아무 일이 없는 단추로 두지 않는다
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "CreateAction" ) } ) && _document.createAction( _newActionName, _newActionValueType ) )
                    _newActionName = "";
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "CreateActionTip" ) );

            EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "NewLayerName" ), "New Layer Name" ), _newLayerName, EditorWidth::columns( InputMapPanelInternal::kNameFieldColumns ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NewLayerNameTip" ) );
            ImGui::SameLine();
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Priority" ) );
            EditorChrome::setNextItemWidthColumns( InputMapPanelInternal::kPriorityInputColumns );
            EditorWidgets::inputInt( SW_WIDGET_ID( "##LayerPriority" ), &_newLayerPriority );
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.canCreateLayer( _newLayerName ) == false );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "CreateLayer" ) } ) && _document.createLayer( _newLayerName, _newLayerPriority ) )
                    _newLayerName = "";
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "CreateLayerTip" ) );
        }
    }

    void InputMapPanel::drawCaptureModal()
    {
        if ( _document.isCapturingKey() == false )
            return;

        EditorInputGUI::openPopup( "Press Key / Button To Bind" );
        if ( const ScopedEditorPopup popupScope = EditorWidgets::beginCenteredModal( "Press Key / Button To Bind" ) )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "BindingForAction", TextArgumentList().addText( "action", _document.getSelectedAction().c_str() ) ).c_str() );
            ImGui::TextUnformatted( SW_LOCKEY( "EditorInputMap", "CaptureInstruction" ) );
            ImGui::Separator();

            // 실시간 활성 입력 감지. 바인딩 창은 ImGui 모달이라 떠 있는 동안 ImGui 가 키보드를 가져가고(`WantCaptureKeyboard`),
            // 에디터는 그 키를 게임 입력으로 넘기지 않는다(`ImGuiEditor::processEvent`). 그래서 키는 창이 받은 곳(ImGui)에서 읽는다.
            // 판단(조합 · Esc · 수식 키 하나)은 문서가 한다. 패드 버튼은 게임 입력에 그대로 닿는다.
            InputMapViewModel::CaptureFrame captureFrame{};
            (void)ImGuiKeyForward::tryGetPressedChord( captureFrame._chordKey, captureFrame._modifierMask ); // 없으면 칸이 비어 있다
            captureFrame._pressedKey           = ImGuiKeyForward::findPressedKey();
            captureFrame._bPendingModifierDown = ImGuiKeyForward::isKeyDown( _document.getPendingCaptureModifier() );
            _document.advanceKeyCapture( captureFrame );
            _document.pollGamepadCapture();
            if ( _document.isCapturingKey() == false )
                ImGui::CloseCurrentPopup();

            // 키를 누를 수 없는 키(Esc · 창이 먼저 받는 키)는 버튼 목록으로 고른다
            {
                const ScopedEditorChild childScope = EditorWidgets::beginChild( "KeyGrid", EditorSize{ EditorWidth::columns( InputMapPanelInternal::kKeyGridColumns ), EditorHeight::lines( InputMapPanelInternal::kKeyGridLines ) }, ImGuiChildFlags_Borders );
                for ( int32 keyIndex = 1; keyIndex < static_cast<int32>( Key::Count ); ++keyIndex )
                {
                    const Key   key      = static_cast<Key>( keyIndex );
                    const utf8* pKeyName = EnumNameCache::getEnumName( key );
                    if ( StringUtil::isNullOrEmpty( pKeyName ) == false )
                    {
                        const ImVec2 keySize = EditorChrome::measureTextExtent( EditorTextExtent::ofText( InputMapPanelInternal::kKeyButtonColumns, InputMapPanelInternal::kKeyButtonLines ) );
                        if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( pKeyName, EditorSize::measured( keySize ) ) ) )

                        {
                            (void)_document.finishKeyCapture( key );
                            ImGui::CloseCurrentPopup();
                            break;
                        }
                        if ( ( keyIndex % 5 ) != 0 )
                            ImGui::SameLine();
                    }
                }
            }

            const ImVec2 cancelSize = EditorChrome::measureTextExtent( EditorTextExtent::ofText( InputMapPanelInternal::kCancelButtonColumns, 0.0f ) );
            if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( SW_LOCKEY( "EdVerb", "Cancel" ), EditorSize::measured( cancelSize ) ) ) )
            {
                _document.cancelKeyCapture();
                ImGui::CloseCurrentPopup();
            }
        }
    }

    void InputMapPanel::drawDeviceMonitorTab()
    {
        // 장치 값은 모델이 한 번 모은다 — 패널은 입력 매니저를 쥐지 않는다(MVVM).
        InputMapViewModel::gatherDeviceState( _deviceState );

        // 1) 활성 장치 상태
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "ActiveDevice" ) );

        ImGui::SameLine();
        EditorThemeUtil::textSuccess( _deviceState._pActiveDeviceName );
        ImGui::Separator();

        drawKeyboardMonitor( _deviceState );

        drawMouseMonitor( _deviceState );

        drawGamepadMonitor( _deviceState );
    }

    void InputMapPanel::drawKeyboardMonitor( const InputMapDeviceState& state )
    {
        // 2) 키보드 실시간 모니터
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "KeyboardStatus" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "HeldKeys" ) );
            ImGui::SameLine();
            bool bAnyKey = false;
            for ( const Key key : state._listHeldKey )
            {
                const utf8* pName = EnumNameCache::getEnumName( key );
                if ( pName != nullptr )
                {
                    ImGui::SameLine();
                    {
                        const ScopedEditorStyle textColor{
                            { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
                        };
                        ImGui::Text( "[%s]", pName );
                    }
                    bAnyKey = true;
                }
            }
            if ( bAnyKey == false )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "None" ) );
        }
    }

    void InputMapPanel::drawMouseMonitor( const InputMapDeviceState& state )
    {
        // 3) 마우스 실시간 모니터
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "MouseStatus" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            const int32   mx       = state._mousePosition._x;
            const int32   my       = state._mousePosition._y;
            const int32   dx       = state._mouseDelta._x;
            const int32   dy       = state._mouseDelta._y;
            const float32 smoothDx = state._mouseSmoothDelta._x;
            const float32 smoothDy = state._mouseSmoothDelta._y;

            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Position", TextArgumentList().addInteger( "mx", static_cast<int64>( mx ) ).addInteger( "my", static_cast<int64>( my ) ) ).c_str() );
            ImGui::SameLine( EditorChrome::measureColumns( InputMapPanelInternal::kMouseSecondColumn ) );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Delta", TextArgumentList().addInteger( "dx", static_cast<int64>( dx ) ).addInteger( "dy", static_cast<int64>( dy ) ) ).c_str() );
            ImGui::SameLine( EditorChrome::measureColumns( InputMapPanelInternal::kMouseThirdColumn ) );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "SmoothDelta", TextArgumentList().addDecimal( "smoothDx", static_cast<float64>( smoothDx ), 2 ).addDecimal( "smoothDy", static_cast<float64>( smoothDy ), 2 ) ).c_str() );

            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Wheel", TextArgumentList().addDecimal( "mouseWheel", static_cast<float64>( state._mouseWheel ), 2 ) ).c_str() );
            ImGui::SameLine( EditorChrome::measureColumns( InputMapPanelInternal::kMouseSecondColumn ) );
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Buttons" ) );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( state._bMouseLeftDown ? SW_THEME_COLOR( "Signal", "Success" ) : SW_THEME_COLOR( "Base", "TextMuted" ) ), "[L]" );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( state._bMouseRightDown ? SW_THEME_COLOR( "Signal", "Success" ) : SW_THEME_COLOR( "Base", "TextMuted" ) ), "[R]" );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( state._bMouseMiddleDown ? SW_THEME_COLOR( "Signal", "Success" ) : SW_THEME_COLOR( "Base", "TextMuted" ) ), "[M]" );
        }
    }

    void InputMapPanel::drawGamepadMonitor( const InputMapDeviceState& state )
    {
        // 4) 게임패드 실시간 모니터
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "Gamepad0Status" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            if ( state._bGamepadConnected )
            {
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Battery", TextArgumentList().addText( "level", state._pBatteryName ) ).c_str() );

                drawGamepadStickVisualizer( SW_LOCKEY( "EdWidget", "LeftStick" ), state._leftStick._x, state._leftStick._y, state._stickDeadzone );
                // 스틱 그림은 DPI 배율을 따르는 그룹이라 고정 x 대신 앞 그룹 끝에 잇는다.
                ImGui::SameLine();
                drawGamepadStickVisualizer( SW_LOCKEY( "EdWidget", "RightStick" ), state._rightStick._x, state._rightStick._y, state._stickDeadzone );

                ImGui::SameLine();
                {
                    const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                    ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "LeftTrigger", TextArgumentList().addDecimal( "leftTrigger", static_cast<float64>( state._leftTrigger ), 2 ) ).c_str() );
                    EditorWidgets::progressBar( state._leftTrigger, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( InputMapPanelInternal::kTriggerBarColumns, InputMapPanelInternal::kTriggerBarLines ) ) ) );
                    ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RightTrigger", TextArgumentList().addDecimal( "rightTrigger", static_cast<float64>( state._rightTrigger ), 2 ) ).c_str() );
                    EditorWidgets::progressBar( state._rightTrigger, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( InputMapPanelInternal::kTriggerBarColumns, InputMapPanelInternal::kTriggerBarLines ) ) ) );
                }

                ImGui::Separator();
                ImGui::TextUnformatted( SW_LOCKEY( "EdText", "HapticVibrationTest" ) );
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "LeftMotor" ) );
                EditorChrome::setNextItemWidthColumns( InputMapPanelInternal::kMotorSliderColumns );
                EditorWidgets::sliderFloat( SW_WIDGET_ID( "##LeftMotor" ), &_testVibrationLeft, 0.0f, 1.0f );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "LeftMotorTip" ) );
                ImGui::SameLine();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "RightMotor" ) );
                EditorChrome::setNextItemWidthColumns( InputMapPanelInternal::kMotorSliderColumns );
                EditorWidgets::sliderFloat( SW_WIDGET_ID( "##RightMotor" ), &_testVibrationRight, 0.0f, 1.0f );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RightMotorTip" ) );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "TestPulse03s" ), SW_LOCKEY( "EditorInputMap", "TestPulseTip" ) ) ) )
                    InputMapViewModel::playGamepadVibration( _testVibrationLeft, _testVibrationRight, InputMapPanelInternal::kTestVibrationDuration );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Stop" ), SW_LOCKEY( "EditorInputMap", "StopVibrationTip" ) ) ) )
                    InputMapViewModel::stopGamepadVibration();
            }
            else
            {
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorInputMap", "NoGamepad" ) );
            }
        }
    }

    void InputMapPanel::drawGamepadStickVisualizer( const utf8* pLabel, float32 stickX, float32 stickY, float32 deadzone )
    {
        {
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
            ImGui::Text( "%s", pLabel );
            const ImVec2  position = ImGui::GetCursorScreenPos();
            const float32 radius   = InputMapPanelInternal::kStickRadius.toScreen();
            const ImVec2  center   = ImVec2( position.x + radius, position.y + radius );

            ImDrawList* pDraw = ImGui::GetWindowDrawList();
            pDraw->AddCircleFilled( center, radius, EditorColorUtil::toImU32( SW_THEME_COLOR( "InputOverlay", "StickBase" ) ) );
            pDraw->AddCircle( center, radius, EditorColorUtil::toImU32( SW_THEME_COLOR( "InputOverlay", "StickRing" ) ) );
            constexpr float32 kDeadzoneBrightness = 0.35f;
            pDraw->AddCircle( center, radius * deadzone, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Error" ).scaleBrightness( kDeadzoneBrightness ) ) );

            const ImVec2 dotPosition = ImVec2( center.x + stickX * radius, center.y - stickY * radius );
            pDraw->AddCircleFilled( dotPosition, InputMapPanelInternal::kStickDotRadius.toScreen(), EditorColorUtil::toImU32( SW_THEME_COLOR( "InputOverlay", "StickDot" ) ) );

            EditorWidgets::dummy( EditorSize::measured( radius * 2.0f, radius * 2.0f ) );
            ImGui::Text( "X: %+.2f  Y: %+.2f", static_cast<float64>( stickX ), static_cast<float64>( stickY ) );
        }
    }

    void InputMapPanel::drawInputGraphTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "RealTimeInputGraphsLast120Frames" ) );
        ImGui::SameLine();
        bool bPaused = _document.isPlotPaused();
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "PauseGraph" ), &bPaused } ) )
            _document.setPlotPaused( bPaused );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PauseGraphTip" ) );

        ImGui::Separator();

        // ImGui 는 이어진 배열을 받으므로 채널마다 링을 오래된 것부터 한 줄로 펴서 그린다.
        const InputMapViewModel::PlotSamples& plot = _document.getPlotSamples();
        float32                               arrValue[InputMapViewModel::kPlotSampleCount];
        const auto                            plotChannel = [&]( const utf8* pLabel, float32 InputMapViewModel::PlotSample::* pChannel, const utf8* pOverlay, float32 minValue, float32 maxValue, float32 heightLines )
        {
            uint32 count{ 0 };
            for ( const InputMapViewModel::PlotSample& sample : plot )
            {
                arrValue[count++] = sample.*pChannel;
            }
            EditorWidgets::plotLines( pLabel, arrValue, static_cast<int32>( count ), 0, pOverlay, minValue, maxValue, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, heightLines ) ) ) );
        };
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "GamepadLeftStickXY" ) );
        plotChannel( "Stick X", &InputMapViewModel::PlotSample::_leftStickX, "X [-1.0 ~ +1.0]", -1.0f, 1.0f, InputMapPanelInternal::kStickPlotLines );
        plotChannel( "Stick Y", &InputMapViewModel::PlotSample::_leftStickY, "Y [-1.0 ~ +1.0]", -1.0f, 1.0f, InputMapPanelInternal::kStickPlotLines );

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "AnalogTriggersLTRT" ) );
        plotChannel( "LT", &InputMapViewModel::PlotSample::_triggerL, "Left [0.0 ~ 1.0]", 0.0f, 1.0f, InputMapPanelInternal::kPlotLines );
        plotChannel( "RT", &InputMapViewModel::PlotSample::_triggerR, "Right [0.0 ~ 1.0]", 0.0f, 1.0f, InputMapPanelInternal::kPlotLines );

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "MouseDeltaSpeedDXDY" ) );
        plotChannel( "dX", &InputMapViewModel::PlotSample::_mouseDeltaX, "Delta X", -InputMapPanelInternal::kMouseDeltaPlotRange, InputMapPanelInternal::kMouseDeltaPlotRange, InputMapPanelInternal::kPlotLines );
        plotChannel( "dY", &InputMapViewModel::PlotSample::_mouseDeltaY, "Delta Y", -InputMapPanelInternal::kMouseDeltaPlotRange, InputMapPanelInternal::kMouseDeltaPlotRange, InputMapPanelInternal::kPlotLines );
    }

    void InputMapPanel::drawInputSimulatorTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "VirtualInputInjectorGameplayMacroSimulator" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "InjectorHint" ) );
        ImGui::Separator();

        ImGui::Text( "1) Key Event Injector:" );
        // 고를 키는 열거자 목록 하나이고 이름은 `EnumNameCache::getEnumName` 이 준다.
        static constexpr Key kArrKey[] = { Key::Space, Key::Enter, Key::Escape, Key::W, Key::A, Key::S, Key::D, Key::E, Key::F, Key::LeftShift, Key::LeftControl };
        const utf8*          arrKeyName[SW_COUNT_OF( kArrKey )]{};
        for ( size_t index = 0; index < SW_COUNT_OF( kArrKey ); ++index )
        {
            arrKeyName[index] = EnumNameCache::getEnumName( kArrKey[index] );
        }

        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Key" ) );
        EditorChrome::setNextItemWidthColumns( InputMapPanelInternal::kInjectKeyComboColumns );
        EditorWidgets::combo( SW_WIDGET_ID( "##Key" ), &_keyToInject, arrKeyName, static_cast<int32>( SW_COUNT_OF( kArrKey ) ) );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "InjectKeyDown" ), SW_LOCKEY( "EditorInputMap", "InjectKeyDownTip" ) ) ) )
            InputMapViewModel::postKey( kArrKey[_keyToInject], true );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "InjectKeyUp" ), SW_LOCKEY( "EditorInputMap", "InjectKeyUpTip" ) ) ) )
            InputMapViewModel::postKey( kArrKey[_keyToInject], false );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "TapKeyDownUp" ), SW_LOCKEY( "EditorInputMap", "TapKeyTip" ) ) ) )
        {
            InputMapViewModel::postKey( kArrKey[_keyToInject], true );
            InputMapViewModel::postKey( kArrKey[_keyToInject], false );
        }

        ImGui::Separator();
        ImGui::Text( "2) Virtual Stick 2D Slider:" );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "SimStickX" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##SimStickX" ), &_virtualStick._x, -1.0f, 1.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "SimStickXTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "SimStickY" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##SimStickY" ), &_virtualStick._y, -1.0f, 1.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "SimStickYTip" ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "InjectStickTilt" ) } ) )
            InputMapViewModel::setVirtualStick( _virtualStick );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "InjectStickTip" ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ResetStickToCenter" ) } ) )
        {
            _virtualStick = float2{ 0.0f, 0.0f };
            InputMapViewModel::setVirtualStick( _virtualStick );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "ResetStickTip" ) );
    }

    void InputMapPanel::drawInputReplayTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "InputReplayRecorderDeterministicQAPlayback" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "ReplayHint" ) );
        ImGui::Separator();

        (void)EditorWidgets::drawEditableAssetPath( "##ReplayFile", _document.editReplayFilePath(), EditorWidth::columns( InputMapPanelInternal::kReplayFileColumns ) ); // 확정한 경로만 Save · Load 가 쓴다
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "ReplayFileTip" ) );

        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "SaveReplay" ), SW_LOCKEY( "EditorInputMap", "SaveReplayTip" ) ) ) )
            _document.saveReplay();

        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "LoadReplay" ), SW_LOCKEY( "EditorInputMap", "LoadReplayTip" ) ) ) )
            _document.loadReplay();

        ImGui::Separator();

        const InputMapViewModel::ReplayView replay   = _document.gatherReplayView();
        const bool                          bPlaying = _document.isReplayPlaying();
        drawRecordControls( replay, bPlaying );

        ImGui::Separator();

        // 재생 제어. 재생은 리플레이를 붙이는 것이고, 일시정지는 그 프레임으로 seekTo 하는 것이다(상태를 재현한 뒤 분리한다). 탐색도 seekTo 다.
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "PlaybackControlsTotalFrames", TextArgumentList().addInteger( "frameCount", static_cast<int64>( replay._frameCount ) ).addDecimal( "totalDuration", static_cast<float64>( replay._totalDuration ), 2 ) ).c_str() );
        const uint32 currentFrame = _document.getReplayCurrentFrame();
        drawPlaybackControls( replay, bPlaying, currentFrame );

        if ( replay._bHasCurrentFrame )
        {
            fixed_string<constant::buffer::kMax128> frameBuffer;
            formatstring( frameBuffer, "Frame #%# | DeltaTime: %.4fs | Events: %#", currentFrame,
                          static_cast<float64>( replay._currentDeltaTime ), replay._currentEventCount );
            EditorThemeUtil::textInfo( frameBuffer.c_str() );
        }
    }

    void InputMapPanel::drawRecordControls( const InputMapViewModel::ReplayView& replay, bool bPlaying )
    {
        // 녹화 제어
        if ( replay._bRecording )
        {
            {
                const ScopedEditorStyle textColor{
                    { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
                };
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RECORDINGLIVEINPUTSFrames", TextArgumentList().addInteger( "frameCount", static_cast<int64>( replay._frameCount ) ) ).c_str() );
            }
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, "■ Stop Recording", SW_LOCKEY( "EditorInputMap", "StopRecordingTip" ) ) ) )
                _document.stopRecording();
        }
        else if ( bPlaying == false )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, "● Start Recording" } ) )
                _document.startRecording();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StartRecordingTip" ) );
        }
    }

    void InputMapPanel::drawPlaybackControls( const InputMapViewModel::ReplayView& replay, bool bPlaying, uint32 currentFrame )
    {
        if ( bPlaying )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, "⏸ Pause" } ) )
                _document.seekReplay( currentFrame );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PauseReplayTip" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, "⏹ Stop", SW_LOCKEY( "EditorInputMap", "StopReplayTip" ) ) ) )
                _document.seekReplay( 0 );
        }
        else
        {
            if ( replay._bRecording == false && replay._frameCount > 0 )
            {
                if ( EditorWidgets::drawButton( { EditorButtonType::Text, "▶ Play Replay" } ) )
                    _document.playReplay();
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PlayReplayTip" ) );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, "⏮ Step Back", SW_LOCKEY( "EditorInputMap", "StepBackTip" ) ) ) && currentFrame > 0 )
                    _document.seekReplay( currentFrame - 1 );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, "⏭ Step Forward (1 Frame)", SW_LOCKEY( "EditorInputMap", "StepForwardTip" ) ) ) )
                    _document.seekReplay( currentFrame + 1 );

                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "TimelineFrame" ) );
                EditorTimeline ruler;
                ruler._pID                        = "##TimelineFrame";
                ruler._viewEnd                    = static_cast<float64>( replay._frameCount );
                ruler._rangeEnd                   = static_cast<float64>( replay._frameCount );
                ruler._time                       = static_cast<float64>( currentFrame );
                ruler._snap                       = 1.0; // 정수 프레임
                ruler._pTooltip                   = SW_LOCKEY( "EditorInputMap", "TimelineFrameTip" );
                const EditorTimelineResult result = ruler.drawRuler( _replayTimeline );
                if ( result._bTimeChanged != SW_FALSE )
                    _document.seekReplay( MathUtil::roundToInt<uint32>( result._time ) );
            }
        }
    }

    void InputMapPanel::drawViewportOverlayTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "GameViewportOnScreenControllerOverlayHUDSettings" ) );
        ImGui::Separator();

        ViewportInputOverlayConfig& config = InputMapViewModel::editViewportOverlay();

        bool bEnabled = ( config._bEnabled == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "EnableViewportOnScreenHUDOverlay" ), &bEnabled } ) )
            config._bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayEnableTip" ) );

        ImGui::Separator();

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "ScreenAnchorPosition" ) );
        (void)EditorWidgets::comboEnum( SW_WIDGET_ID( "##ScreenAnchorPosition" ), config._position );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayAnchorTip" ) );

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "HUDOpacity" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##HUDOpacity" ), &config._opacity, InputMapPanelInternal::kMinOverlayOpacity, 1.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayOpacityTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "HUDScale" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##HUDScale" ), &config._scale, 0.5f, 2.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayScaleTip" ) );

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "VisibleHUDElements" ) );

        bool bStick = ( config._bShowStick == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Show2DStickTriggerGauges" ), &bStick } ) )
            config._bShowStick = bStick ? SW_TRUE : SW_FALSE;

        bool bButtons = ( config._bShowButtons == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "ShowFaceButtonsABXY" ), &bButtons } ) )
            config._bShowButtons = bButtons ? SW_TRUE : SW_FALSE;

        bool bShowHistory = ( config._bShowCommandHistory == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "ShowLiveActionTriggerStream" ), &bShowHistory } ) )
            config._bShowCommandHistory = bShowHistory ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayHistoryTip" ) );
    }

    bool InputMapPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return InputMapViewModel::isDocumentPath( assetPath );
    }

    ReadResult InputMapPanel::loadDocument( string_view path )
    {
        return _document.openDocument( getAssetWriter(), path ); // 실패는 모델이 알리고 편집 중인 바인딩은 그대로다
    }

    string InputMapPanel::getDefaultDocumentPath() const
    {
        return InputMapViewModel::getDefaultDocument();
    }

    string InputMapPanel::captureDocumentText() const
    {
        return _document.captureText( getLoadedAssetPath() );
    }

    bool InputMapPanel::applyDocumentText( string_view text )
    {
        return _document.applyText( getLoadedAssetPath(), text ); // 읽지 못하면 모델이 전 글로 돌려놓고 이유를 남겼다
    }

    bool InputMapPanel::saveDocument( AssetWriter& writer )
    {
        return _document.saveDocument( writer, getLoadedAssetPath() );
    }
} // namespace sw::editor
