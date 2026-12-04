#include "pch.h"

#include "Editor/Panels/InputMap/InputMapPanel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/Backend/ImGuiKeyForward.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorTimeline.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Viewport/ViewportInputOverlay.h"

#include "Engine/Input/InputGlyphStyle.h"
#include "Engine/Input/Map/InputGlyphResolver.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/InputCore/GamepadButton.h"
#include "Engine/InputCore/Key.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( InputMapPanel, InputMapPanel::kPanelID, EditorPanelCategory::Tool, 1800 );

    namespace
    {
        /** @brief 이 TU 전용 도우미 모음입니다. 유니티 빌드에서 이름이 충돌하지 않도록 TU 이름을 붙입니다. */
        struct InputMapPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 128.0f, 34.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr Color           kStickBg{ Color::fromBytes( 30, 30, 30, 255 ) };
            static constexpr Color           kStickRing{ Color::fromBytes( 100, 100, 100, 255 ) };
            static constexpr Color           kStickDeadzone{ Color::fromBytes( 80, 40, 40, 255 ) };
            static constexpr Color           kStickDot{ Color::fromBytes( 50, 200, 50, 255 ) };
            static constexpr EditorPx        kStickRadius{ 50.0f };
            static constexpr EditorPx        kStickDotRadius{ 6.0f };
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

            /** @brief 마우스 버튼 상태 문구의 색입니다. 눌림과 뗌에 따라 다릅니다. */
            static constexpr Color kButtonDownText{ 0.2f, 1.0f, 0.2f, 1.0f };
            static constexpr Color kButtonUpText{ 0.4f, 0.4f, 0.4f, 1.0f };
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
        , _arrActionFilter{}
        , _listVisibleAction{}
        , _listActionConflictView{}
        , _replayTimeline{}
        , _testComboPattern{ "236P" }
        , _testVibrationLeft{ 0.5f }
        , _testVibrationRight{ 0.5f }
        , _simStick{}
        , _newActionValueType{ InputActionValueType::Boolean }
        , _newLayerPriority{ 0 }
        , _simKeyToInject{ 1 }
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
        if ( const EditorTabScope tabBar = EditorWidgets::beginTabBar( "InputEditorTabs" ) )
        {
            const ImGuiTabItemFlags mappingsFlags = _bSelectFirstTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            _bSelectFirstTab                      = SW_FALSE;
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Mappings" ), mappingsFlags ) )
                drawMappingsTab();
            {
                const EditorTabScope debugTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Debug" ) );
                EditorAutomationMarks::record( "inputMap.tab.debug" );
                if ( debugTab )
                    drawDebugTab();
            }
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "ReplayInject" ) ) )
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
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "RevertAllToDefault" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RevertAllToDefault" ) } ) )
            _document.resetAllBindingsToDefault();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RevertAllTip" ) );
        if ( isDocumentDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textWarning( SW_LOCKEY( "EditorInputMap", "UnsavedChanges" ) );
        }
        _document.refreshConflicts();
        const vector<InputMapConflict>& listConflict = _document.getConflicts();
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
        const float32 listWidth  = MathUtil::max( availWidth * 0.42f, EditorChrome::measureTextExtent( EditorTextExtent::ofText( 27.0f, 0.0f ) ).x );
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "InputMapLeft", EditorSize{ EditorWidth::measured( listWidth ), EditorHeight::inherit() }, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX ) )
        {
            drawActionList();
            drawLayerList();
            drawAddActionSection();
        }
        ImGui::SameLine();
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "InputMapRight", EditorSize::inherit(), ImGuiChildFlags_Borders ) )
            drawActionDetails();
    }

    void InputMapPanel::drawSourceFiles()
    {
        const InputMap& inputMap = _document.getInputMap();
        if ( InputMapViewModel::isSourceListPath( getLoadedAssetPath() ) == false || inputMap.getSourceCount() == 0 )
            return;
        const EditorTreeNodeScope openHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EditorInputMap", "BundleFiles" ) } );
        const bool                bOpen      = openHeader.isOpen();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "BundleFilesTip" ) );
        if ( bOpen == false )
            return;
        for ( uint32 sourceIndex = 0; sourceIndex < inputMap.getSourceCount(); ++sourceIndex )
        {
            ImGui::TextUnformatted( inputMap.getSourceAssetPath( sourceIndex ).c_str() );
        }
    }

    void InputMapPanel::drawActionList()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Actions" ) );
        EditorWidgets::drawSearchField( "##inputMapActionFilter", _arrActionFilter, constant::buffer::kMax64, SW_LOCKEY( "EditorInputMap", "FilterActionsHint" ), EditorWidth::fill(), true, "inputMap.filter" );
        const EditorListFilter filter{ string_view( _arrActionFilter ) };
        const InputMap&        inputMap = _document.getInputMap();
        _document.collectVisibleActions( filter, _listVisibleAction );
        if ( _listVisibleAction.empty() )
        {
            if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorInputMap", "NoActionsHint" ) );
        }
        for ( const hashed_string& actionName : _listVisibleAction )
        {
            const bool          bConflict = InputMapConflict::isInvolved( _document.getConflicts(), actionName );
            const bool          bDown     = inputMap.isActionDown( actionName );
            const EditorIDScope idScope( actionName.c_str() );
            {
                EditorStyleScope textColor;
                if ( bConflict )
                    textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) } );
                if ( EditorWidgets::drawSelectable( { actionName.c_str(), _document.getSelectedAction() == actionName.view() } ) )
                    _document.selectAction( actionName.view() );
            }
            EditorAutomationMarks::recordFormat( "inputMap.action.%#", actionName.c_str() );
            if ( bConflict )
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "ActionConflictTip" ) );
            // 키 글리프는 오른쪽 끝에 맞춘다 — 고정 폭으로 비워 두면 "[ LeftControl+... ]" 같은 긴 글리프가 잘린다.
            const string glyphText = bDown ? string{ "DOWN" } : InputGlyphResolver::findActionGlyph( inputMap, actionName );
            ImGui::SameLine( MathUtil::max( ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize( glyphText.c_str() ).x - ImGui::GetStyle().ItemSpacing.x, 0.0f ) );
            if ( bDown )
                EditorThemeUtil::textSuccess( glyphText.c_str() );
            else
                ImGui::TextDisabled( "%s", glyphText.c_str() );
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
        // 묶음을 고칠 때는 저장이 어느 파일로 가는지 보인다 — 공통 파일을 고치면 다른 게임도 바뀐다.
        if ( InputMapViewModel::isSourceListPath( getLoadedAssetPath() ) )
        {
            const string sourceText = _document.describeActionSource( action );
            ImGui::TextDisabled( "%s", sourceText.c_str() );
        }
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "StateHoldS", TextArgumentList().addText( "phase", _document.describeActionState( action ) ).addDecimal( "holdSeconds", static_cast<float64>( inputMap.getActionHeldSeconds( action ) ), 2 ) ).c_str() );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdLabel", "ResetToDefault" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdLabel", "ResetToDefault" ) } ) )
            (void)_document.resetActionToDefault( action );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "ResetActionTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorInputMap", "DeleteAction" ) ) );
        const bool bDeleteAction = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EditorInputMap", "DeleteAction" ) } );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "DeleteActionTip" ) );

        // 바인딩마다 키(글리프), 레이어, 발화 규칙(트리거), 다시 잡기 · 지우기 버튼을 둔다.
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Bindings" ) );
        const uint32 bindingCount = inputMap.getBindingCount( action );
        int32        removeIndex  = constant::invalid_index::kInt32;
        for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
        {
            const ActionBinding* pBinding = inputMap.getBinding( action, bindIndex );
            if ( pBinding == nullptr )
                continue;
            const EditorIDScope idScope( static_cast<int32>( bindIndex ) );
            if ( drawBindingRow( action, bindIndex, *pBinding ) )
                removeIndex = static_cast<int32>( bindIndex );
        }
        const hashed_string newBindingLayer = _document.findNewBindingLayer( action );
        if ( bindingCount == 0 )
        {
            // 바인딩이 없는 액션은 새 바인딩의 레이어를 사용자가 고른다. 맵이 정하는 기본 레이어는 없다.
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "NoBindings" ) );
            EditorWidth::measured( ImGui::GetFontSize() * ( SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) - SW_THEME_METRIC( "Layout", "InputMapLayerColumnEm" ) - 0.5f ) ).applyToNextItem();
            {
                const EditorMenuScope combo = EditorWidgets::beginCombo( "##newBindingLayer", newBindingLayer.c_str() );
                if ( combo.isOpen() )
                {
                    for ( const hashed_string& layer : inputMap.getLayerNames() )
                    {
                        if ( EditorWidgets::drawSelectable( { layer.c_str(), layer == newBindingLayer } ) )
                            _document.selectNewBindingLayer( layer );
                    }
                }
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "BindingLayerTip" ) );
            ImGui::SameLine();
        }
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( newBindingLayer.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EditorInputMap", "AddBinding" ) } ) )
                _document.beginNewBindingCapture();
        }
        EditorAutomationMarks::record( "inputMap.addBinding" );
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
        InputSlot       slot{};
        const InputMap& inputMap    = _document.getInputMap();
        const bool      bRebindable = inputMap.findRebindSlot( action, bindIndex, slot );
        ImGui::Text( "%u  %s", bindIndex, _document.describeBinding( action, bindIndex ).c_str() );
        ImGui::SameLine( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "InputMapLayerColumnEm" ) );
        drawBindingLayerCombo( action, bindIndex );
        const bool bTriggerProperties = InputMapViewModel::canSaveTriggerProperties( binding._kind ); // 파일에 남지 않는 칸은 보이지 않는다
        if ( bTriggerProperties )
        {
            ImGui::SameLine( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) );
            drawTriggerCombo( action, bindIndex );
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Rebind" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bRebindable == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Rebind" ) } ) )
                _document.beginKeyCapture( bindIndex );
        }
        if ( bRebindable == false )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NotRebindableTip" ) );
        else
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RebindTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Remove" ) ) );
        const bool bRemove = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RemoveBindingTip" ) );
        if ( bTriggerProperties )
            drawTriggerParams( action, bindIndex, binding, rightEdgeX );
        return bRemove;
    }

    void InputMapPanel::drawBindingLayerCombo( const hashed_string& action, uint32 bindIndex )
    {
        const InputMap&     inputMap = _document.getInputMap();
        const hashed_string current  = inputMap.findBindingLayer( action, bindIndex );
        // 레이어 열과 다음 열 사이를 채운다. 다음 열 앞에 한 칸을 띄운다.
        EditorWidth::measured( ImGui::GetFontSize() * ( SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) - SW_THEME_METRIC( "Layout", "InputMapLayerColumnEm" ) - 0.5f ) ).applyToNextItem();
        const EditorMenuScope combo = EditorWidgets::beginCombo( "##layer", current.c_str() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "BindingLayerTip" ) );
        if ( combo.isOpen() == false )
            return;
        for ( const hashed_string& layer : inputMap.getLayerNames() )
        {
            if ( EditorWidgets::drawSelectable( { layer.c_str(), layer == current } ) && layer != current )
                (void)_document.setBindingLayer( action, bindIndex, layer );
        }
    }

    void InputMapPanel::drawTriggerCombo( const hashed_string& action, uint32 bindIndex )
    {
        // 가장 긴 트리거 이름(HoldThreshold · HoldAndRelease)이 잘리지 않을 만큼 — 고정 8 em 이면 "HoldThresho" 로 끊긴다.
        EditorWidth::measured( ImGui::CalcTextSize( "HoldAndRelease" ).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f ).applyToNextItem();
        const InputMap&       inputMap = _document.getInputMap();
        const ActionTrigger   trigger  = inputMap.getBindingTrigger( action, bindIndex );
        const utf8*           pCurrent = getEnumName( trigger );
        const EditorMenuScope combo    = EditorWidgets::beginCombo( "##trigger", pCurrent != nullptr ? pCurrent : "?" );
        EditorAutomationMarks::recordFormat( "inputMap.binding.%#.trigger", static_cast<uint64>( bindIndex ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "TriggerTip" ) );
        if ( combo.isOpen() == false )
            return;
        for ( uint32 option = 0; option < static_cast<uint32>( ActionTrigger::Count ); ++option )
        {
            const ActionTrigger value = static_cast<ActionTrigger>( option );
            if ( EditorWidgets::drawSelectable( { getEnumName( value ), value == trigger } ) )
                (void)_document.setBindingTrigger( action, bindIndex, value );
            EditorAutomationMarks::recordFormat( "inputMap.trigger.%#", static_cast<uint64>( option ) );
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
            ImGui::SetCursorPosX( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "InputMapActionColumnEm" ) );
            bLineStart = true;
        }
        if ( bUsesTime )
        {
            float32 editTime = effectiveTime;
            if ( bLineStart == false )
                ImGui::SameLine();
            bLineStart = false;
            EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldNumberEm" ) ).applyToNextItem();
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##time" ), &editTime, 0.01f, 0.01f, 10.0f, "%.2f s" ) )
                (void)_document.setBindingTriggerTime( action, bindIndex, Duration::fromSeconds( editTime ) );
        }
        // MultiTap 만 누름 횟수를 고른다(2 이상).
        if ( bUsesTaps )
        {
            int32 editTaps = static_cast<int32>( binding._tapCount );
            if ( bLineStart == false )
                ImGui::SameLine();
            bLineStart = false;
            EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldTinyEm" ) ).applyToNextItem();
            if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##taps" ), &editTaps, 0.1f, 2, 9, "%d taps" ) )
                (void)_document.setBindingTapCount( action, bindIndex, static_cast<uint8>( MathUtil::clamp( editTaps, 2, 9 ) ) );
        }
        bool bNegate = binding._bNegate;
        if ( bLineStart == false )
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Negate" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Negate" ), &bNegate } ) )
            (void)_document.setBindingNegate( action, bindIndex, bNegate );
    }

    void InputMapPanel::drawActionConflicts( const hashed_string& action )
    {
        // 충돌은 같은 레이어에서 한 입력에 함께 발화하는 다른 액션이다. 이쪽을 다시 잡거나 저쪽 바인딩을 지운다.
        InputMapConflict::collectFor( _document.getConflicts(), action, _listActionConflictView );
        if ( _listActionConflictView.empty() )
            return;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Conflicts" ) );
        for ( size_t index = 0; index < _listActionConflictView.size(); ++index )
        {
            const InputMapConflictView&             view = _listActionConflictView[index];
            const EditorIDScope                     idScope( static_cast<int32>( index ) );
            fixed_string<constant::buffer::kMax256> conflictText;
            formatstring( conflictText.data(), conflictText.capacity(), "%# on %# (layer %#)", InputGlyphResolver::makeSlotGlyph( view._slot, InputGlyphStyle::KeyboardMouse ).c_str(),
                          view._otherAction.c_str(), view._layer.c_str() );
            EditorThemeUtil::textError( conflictText.c_str() );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "RebindThis" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "RebindThis" ) } ) )
                _document.beginKeyCapture( view._bindIndex );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RebindThisTip" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "UnbindOther" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "UnbindOther" ) } ) )
                (void)_document.removeBinding( view._otherAction, view._otherBindIndex ); // 한 프레임에 눌리는 단추는 하나다. 번호가 당겨진 충돌 표는 다음 프레임에 다시 모은다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "UnbindOtherTip" ) );
        }
    }

    void InputMapPanel::drawPromptGlyphs( const hashed_string& action )
    {
        // 플랫폼 글리프는 화면에 표시할 버튼 아이콘이다. 언리얼 CommonUI 의 입력 표시에 해당한다.
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "PromptGlyphs" ) );
        static constexpr InputGlyphStyle kArrStyle[]     = { InputGlyphStyle::KeyboardMouse, InputGlyphStyle::GamepadXbox, InputGlyphStyle::GamepadPlayStation, InputGlyphStyle::GamepadSwitch };
        static constexpr const utf8*     kArrStyleName[] = { "Keyboard / Mouse", "Xbox", "PlayStation", "Switch" };
        for ( size_t index = 0; index < 4; ++index )
        {
            ImGui::TextDisabled( "%s", kArrStyleName[index] );
            ImGui::SameLine( ImGui::CalcTextSize( kArrStyleName[0] ).x + ImGui::GetStyle().ItemSpacing.x * 2.0f ); // 가장 긴 이름 뒤에 맞춘다(고정 폭이면 글꼴에 따라 겹친다)
            ImGui::TextUnformatted( InputGlyphResolver::findActionGlyph( _document.getInputMap(), action, kArrStyle[index] ).c_str() );
        }
    }

    void InputMapPanel::drawDebugTab()
    {
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "Devices" ), EditorTreeNodeFlags::DefaultOpen } ) )
            drawDeviceMonitorTab();
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "Graphs" ) } ) )
            drawInputGraphTab();
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "ViewportHUD" ) } ) )
            drawViewportOverlayTab();
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "CommandPatternTester" ) } ) )
            drawCommandPatternTester();
    }

    void InputMapPanel::drawCommandPatternTester()
    {
        EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "PatternNumpadNotation" ), "Pattern (numpad notation)" ), _testComboPattern, EditorWidth::columns( InputMapPanelInternal::kPatternFieldColumns ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PatternTip" ) );
        ImGui::SameLine();
        if ( _document.getInputMap().getActionBuffer().wasCommandPatternTriggered( sw::hashed_string( _testComboPattern.c_str() ), sw::Duration::fromSeconds( 0.8 ) ) )
            EditorThemeUtil::textSuccess( "MATCHED" );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "WaitingForInput" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "PatternExample" ) );
    }

    void InputMapPanel::drawLayerList()
    {
        const InputMap&              inputMap  = _document.getInputMap();
        const vector<hashed_string>& listLayer = inputMap.getLayerNames();

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "InputLayers" ) } ) )
        {
            if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "LayerTable",
                                                                                 {
                                                                                     { "Layer Name", ImGuiTableColumnFlags_WidthStretch },
                                                                                     EditorTableColumn::fixed( "Active", EditorWidth::px( InputMapPanelInternal::kLayerFlagColumnWidth ) ),
                                                                                     EditorTableColumn::fixed( "Priority", EditorWidth::px( InputMapPanelInternal::kLayerFlagColumnWidth ) ),
                                                                                     EditorTableColumn::fixed( "Stack Status", EditorWidth::px( InputMapPanelInternal::kLayerStatusColumnWidth ) ),
            },
                                                                                 ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg ) )
            {
                for ( const hashed_string& layerName : listLayer )
                {
                    InputMapPanelInternal::beginNamedRow( layerName );
                    bool bEnabled{};
                    {
                        const EditorIDScope idScope( layerName.c_str() );
                        bEnabled = inputMap.isLayerEnabled( layerName );
                        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##Enabled", &bEnabled } ) )
                            _document.setLayerEnabled( sw::hashed_string( layerName.view() ), bEnabled );
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "LayerEnabledTip" ) );
                    }

                    ImGui::TableNextColumn();
                    ImGui::Text( "%d", inputMap.getLayerPriority( layerName ) );

                    ImGui::TableNextColumn();
                    if ( inputMap.getCurrentTopLayer() == layerName.view() )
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
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "AddNewActionLayer" ) } ) )
        {
            EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "NewActionName" ), "New Action Name" ), _newActionName, EditorWidth::columns( InputMapPanelInternal::kNameFieldColumns ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NewActionNameTip" ) );

            ImGui::SameLine();
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Type" ) );
            EditorChrome::setNextItemWidthColumns( 16.0f );
            (void)EditorWidgets::comboEnum( SW_WIDGET_ID( "##Type" ), _newActionValueType );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NewActionTypeTip" ) );

            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "CreateAction" ) ) );
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _document.canCreateAction( _newActionName ) == false ); // 빈 이름 · 있는 이름은 만들 수 없다 — 눌러도 아무 일이 없는 단추로 두지 않는다
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "CreateAction" ) } ) && _document.createAction( _newActionName, _newActionValueType ) )
                    _newActionName = "";
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "CreateActionTip" ) );

            EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "NewLayerName" ), "New Layer Name" ), _newLayerName, EditorWidth::columns( InputMapPanelInternal::kNameFieldColumns ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "NewLayerNameTip" ) );
            ImGui::SameLine();
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Priority" ) );
            EditorChrome::setNextItemWidthColumns( 8.0f );
            EditorWidgets::inputInt( SW_WIDGET_ID( "##LayerPriority" ), &_newLayerPriority );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "CreateLayer" ) ) );
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _document.canCreateLayer( _newLayerName ) == false );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "CreateLayer" ) } ) && _document.createLayer( _newLayerName, _newLayerPriority ) )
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
        if ( const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( "Press Key / Button To Bind" ) )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "BindingForAction", TextArgumentList().addText( "action", _document.getSelectedAction().c_str() ) ).c_str() );
            ImGui::TextUnformatted( SW_LOCKEY( "EditorInputMap", "CaptureInstruction" ) );
            ImGui::Separator();

            // 실시간 활성 입력 감지. 바인딩 창은 ImGui 모달이라 떠 있는 동안 ImGui 가 키보드를 가져가고(`WantCaptureKeyboard`),
            // 에디터는 그 키를 게임 입력으로 넘기지 않는다(`ImGuiEditor::processEvent`). 그래서 키는 창이 받은 곳(ImGui)에서 읽는다.
            // 판단(조합 · Esc · 수식 키 하나)은 문서가 한다. 패드 버튼은 게임 입력에 그대로 닿는다.
            InputMapCaptureFrame captureFrame{};
            (void)ImGuiKeyForward::findPressedChord( captureFrame._chordKey, captureFrame._modifierMask ); // 없으면 칸이 비어 있다
            captureFrame._pressedKey           = ImGuiKeyForward::findPressedKey();
            captureFrame._bPendingModifierDown = ImGuiKeyForward::isKeyDown( _document.getPendingCaptureModifier() );
            _document.advanceKeyCapture( captureFrame );
            _document.pollGamepadCapture();
            if ( _document.isCapturingKey() == false )
                ImGui::CloseCurrentPopup();

            // 키를 누를 수 없는 키(Esc · 창이 먼저 받는 키)는 버튼 목록으로 고른다
            {
                const EditorChildScope childScope = EditorWidgets::beginChild( "KeyGrid", EditorSize{ EditorWidth::columns( 60.0f ), EditorHeight::lines( 11.0f ) }, ImGuiChildFlags_Borders );
                for ( int32 keyIndex = 1; keyIndex < static_cast<int32>( Key::Count ); ++keyIndex )
                {
                    const Key   key      = static_cast<Key>( keyIndex );
                    const utf8* pKeyName = getEnumName( key );
                    if ( StringUtil::isNullOrEmpty( pKeyName ) == false )
                    {
                        const ImVec2 keySize = EditorChrome::measureTextExtent( EditorTextExtent::ofText( 11.0f, 1.25f ) );
                        if ( EditorWidgets::drawButton( EditorButtonDesc::sizedText( pKeyName, EditorSize::measured( keySize ) ) ) )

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

            const ImVec2 cancelSize = EditorChrome::measureTextExtent( EditorTextExtent::ofText( 16.0f, 0.0f ) );
            if ( EditorWidgets::drawButton( EditorButtonDesc::sizedText( SW_LOCKEY( "EdVerb", "Cancel" ), EditorSize::measured( cancelSize ) ) ) )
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
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "KeyboardStatus" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "HeldKeys" ) );
            ImGui::SameLine();
            bool bAnyKey = false;
            for ( const Key key : state._listHeldKey )
            {
                const utf8* pName = getEnumName( key );
                if ( pName != nullptr )
                {
                    ImGui::SameLine();
                    {
                        const EditorStyleScope textColor{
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
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "MouseStatus" ), EditorTreeNodeFlags::DefaultOpen } ) )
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
            ImGui::TextColored( EditorColorUtil::toImVec4( state._bMouseLeftDown ? InputMapPanelInternal::kButtonDownText : InputMapPanelInternal::kButtonUpText ), "[L]" );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( state._bMouseRightDown ? InputMapPanelInternal::kButtonDownText : InputMapPanelInternal::kButtonUpText ), "[R]" );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( state._bMouseMiddleDown ? InputMapPanelInternal::kButtonDownText : InputMapPanelInternal::kButtonUpText ), "[M]" );
        }
    }

    void InputMapPanel::drawGamepadMonitor( const InputMapDeviceState& state )
    {
        // 4) 게임패드 실시간 모니터
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "Gamepad0Status" ), EditorTreeNodeFlags::DefaultOpen } ) )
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
                    const EditorChromeScope groupScope = EditorChrome::beginGroup();
                    ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "LeftTrigger", TextArgumentList().addDecimal( "leftTrigger", static_cast<float64>( state._leftTrigger ), 2 ) ).c_str() );
                    EditorWidgets::progressBar( state._leftTrigger, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 20.0f, 0.75f ) ) ) );
                    ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RightTrigger", TextArgumentList().addDecimal( "rightTrigger", static_cast<float64>( state._rightTrigger ), 2 ) ).c_str() );
                    EditorWidgets::progressBar( state._rightTrigger, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 20.0f, 0.75f ) ) ) );
                }

                ImGui::Separator();
                ImGui::TextUnformatted( SW_LOCKEY( "EdText", "HapticVibrationTest" ) );
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "LeftMotor" ) );
                EditorChrome::setNextItemWidthColumns( 16.0f );
                EditorWidgets::sliderFloat( SW_WIDGET_ID( "##LeftMotor" ), &_testVibrationLeft, 0.0f, 1.0f );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "LeftMotorTip" ) );
                ImGui::SameLine();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "RightMotor" ) );
                EditorChrome::setNextItemWidthColumns( 16.0f );
                EditorWidgets::sliderFloat( SW_WIDGET_ID( "##RightMotor" ), &_testVibrationRight, 0.0f, 1.0f );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "RightMotorTip" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "TestPulse03s" ) ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "TestPulse03s" ) } ) )
                    InputMapViewModel::playGamepadVibration( _testVibrationLeft, _testVibrationRight, Duration::fromSeconds( 0.3 ) );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "TestPulseTip" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Stop" ) ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Stop" ) } ) )
                    InputMapViewModel::stopGamepadVibration();
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StopVibrationTip" ) );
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
            const EditorChromeScope groupScope = EditorChrome::beginGroup();
            ImGui::Text( "%s", pLabel );
            const ImVec2  position = ImGui::GetCursorScreenPos();
            const float32 radius   = InputMapPanelInternal::kStickRadius.toScreen();
            const ImVec2  center   = ImVec2( position.x + radius, position.y + radius );

            ImDrawList* pDraw = ImGui::GetWindowDrawList();
            pDraw->AddCircleFilled( center, radius, EditorColorUtil::toImU32( InputMapPanelInternal::kStickBg ) );
            pDraw->AddCircle( center, radius, EditorColorUtil::toImU32( InputMapPanelInternal::kStickRing ) );
            pDraw->AddCircle( center, radius * deadzone, EditorColorUtil::toImU32( InputMapPanelInternal::kStickDeadzone ) );

            const ImVec2 dotPosition = ImVec2( center.x + stickX * radius, center.y - stickY * radius );
            pDraw->AddCircleFilled( dotPosition, InputMapPanelInternal::kStickDotRadius.toScreen(), EditorColorUtil::toImU32( InputMapPanelInternal::kStickDot ) );

            EditorWidgets::dummy( EditorSize::measured( radius * 2.0f, radius * 2.0f ) );
            ImGui::Text( "X: %+.2f  Y: %+.2f", static_cast<float64>( stickX ), static_cast<float64>( stickY ) );
        }
    }

    void InputMapPanel::drawInputGraphTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "RealTimeInputGraphsLast120Frames" ) );
        ImGui::SameLine();
        bool bPaused = _document.isPlotPaused();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "PauseGraph" ), &bPaused } ) )
            _document.setPlotPaused( bPaused );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PauseGraphTip" ) );

        ImGui::Separator();

        const InputMapPlotSamples& plot        = _document.getPlotSamples();
        const int32                sampleCount = static_cast<int32>( InputMapPlotSamples::kSampleCount );
        const int32                plotOffset  = static_cast<int32>( plot._offset );
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "GamepadLeftStickXY" ) );
        EditorWidgets::plotLines( "Stick X", plot._arrLeftStickX, sampleCount, plotOffset, "X [-1.0 ~ +1.0]", -1.0f, 1.0f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 3.5f ) ) ) );
        EditorWidgets::plotLines( "Stick Y", plot._arrLeftStickY, sampleCount, plotOffset, "Y [-1.0 ~ +1.0]", -1.0f, 1.0f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 3.5f ) ) ) );

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "AnalogTriggersLTRT" ) );
        EditorWidgets::plotLines( "LT", plot._arrTriggerL, sampleCount, plotOffset, "Left [0.0 ~ 1.0]", 0.0f, 1.0f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 3.0f ) ) ) );
        EditorWidgets::plotLines( "RT", plot._arrTriggerR, sampleCount, plotOffset, "Right [0.0 ~ 1.0]", 0.0f, 1.0f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 3.0f ) ) ) );

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "MouseDeltaSpeedDXDY" ) );
        EditorWidgets::plotLines( "dX", plot._arrMouseDeltaX, sampleCount, plotOffset, "Delta X", -100.0f, 100.0f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 3.0f ) ) ) );
        EditorWidgets::plotLines( "dY", plot._arrMouseDeltaY, sampleCount, plotOffset, "Delta Y", -100.0f, 100.0f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 3.0f ) ) ) );
    }

    void InputMapPanel::drawInputSimulatorTab()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "VirtualInputInjectorGameplayMacroSimulator" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInputMap", "InjectorHint" ) );
        ImGui::Separator();

        ImGui::Text( "1) Key Event Injector:" );
        const utf8* arrCommonKeys[] = { "Space", "Enter", "Escape", "W", "A", "S", "D", "E", "F", "Shift", "Control" };
        const Key   arrKeyValues[]  = { Key::Space, Key::Enter, Key::Escape, Key::W, Key::A, Key::S, Key::D, Key::E, Key::F, Key::LeftShift, Key::LeftControl };

        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Key" ) );
        EditorChrome::setNextItemWidthColumns( 20.0f );
        EditorWidgets::combo( SW_WIDGET_ID( "##Key" ), &_simKeyToInject, arrCommonKeys, 11 );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "InjectKeyDown" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "InjectKeyDown" ) } ) )
            InputMapViewModel::postKey( arrKeyValues[_simKeyToInject], true );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "InjectKeyDownTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "InjectKeyUp" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "InjectKeyUp" ) } ) )
            InputMapViewModel::postKey( arrKeyValues[_simKeyToInject], false );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "InjectKeyUpTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "TapKeyDownUp" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "TapKeyDownUp" ) } ) )
        {
            InputMapViewModel::postKey( arrKeyValues[_simKeyToInject], true );
            InputMapViewModel::postKey( arrKeyValues[_simKeyToInject], false );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "TapKeyTip" ) );

        ImGui::Separator();
        ImGui::Text( "2) Virtual Stick 2D Slider:" );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "SimStickX" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##SimStickX" ), &_simStick._x, -1.0f, 1.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "SimStickXTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "SimStickY" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##SimStickY" ), &_simStick._y, -1.0f, 1.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "SimStickYTip" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "InjectStickTilt" ) } ) )
            InputMapViewModel::setVirtualStick( _simStick );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "InjectStickTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "ResetStickToCenter" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ResetStickToCenter" ) } ) )
        {
            _simStick = float2{ 0.0f, 0.0f };
            InputMapViewModel::setVirtualStick( _simStick );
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

        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "SaveReplay" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "SaveReplay" ) } ) )
            _document.saveReplay();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "SaveReplayTip" ) );

        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "LoadReplay" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "LoadReplay" ) } ) )
            _document.loadReplay();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "LoadReplayTip" ) );

        ImGui::Separator();

        const InputMapViewModel::ReplayView replay   = _document.gatherReplayView();
        const bool                          bPlaying = _document.isReplayPlaying();
        drawRecordControls( bPlaying );

        ImGui::Separator();

        // 재생 제어. 재생은 리플레이를 붙이는 것이고, 일시정지는 그 프레임으로 seekTo 하는 것이다(상태를 재현한 뒤 분리한다). 탐색도 seekTo 다.
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "PlaybackControlsTotalFrames", TextArgumentList().addInteger( "frameCount", static_cast<int64>( replay._frameCount ) ).addDecimal( "totalDuration", static_cast<float64>( replay._totalDuration ), 2 ) ).c_str() );
        const uint32 currentFrame = _document.getReplayCurrentFrame();
        drawPlaybackControls( bPlaying, currentFrame );

        if ( replay._bHasCurrentFrame )
        {
            fixed_string<constant::buffer::kMax128> frameBuffer;
            formatstring( frameBuffer.data(), frameBuffer.capacity(), "Frame #%# | DeltaTime: %#s | Events: %#", currentFrame,
                          Fmt( static_cast<float64>( replay._currentDeltaTime ), Format().precision( 4 ) ), replay._currentEventCount );
            EditorThemeUtil::textInfo( frameBuffer.c_str() );
        }
    }

    void InputMapPanel::drawRecordControls( bool bPlaying )
    {
        // 녹화 제어
        const InputMapViewModel::ReplayView replay = _document.gatherReplayView();
        if ( replay._bRecording )
        {
            {
                const EditorStyleScope textColor{
                    { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
                };
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RECORDINGLIVEINPUTSFrames", TextArgumentList().addInteger( "frameCount", static_cast<int64>( replay._frameCount ) ) ).c_str() );
            }
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "■ Stop Recording" ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "■ Stop Recording" } ) )
                _document.stopRecording();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StopRecordingTip" ) );
        }
        else if ( bPlaying == false )
        {
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "● Start Recording" } ) )
                _document.startRecording();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StartRecordingTip" ) );
        }
    }

    void InputMapPanel::drawPlaybackControls( bool bPlaying, uint32 currentFrame )
    {
        if ( bPlaying )
        {
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "⏸ Pause" } ) )
                _document.seekReplay( currentFrame );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PauseReplayTip" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "⏹ Stop" ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "⏹ Stop" } ) )
                _document.seekReplay( 0 );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StopReplayTip" ) );
        }
        else
        {
            const InputMapViewModel::ReplayView replay = _document.gatherReplayView();
            if ( replay._bRecording == false && replay._frameCount > 0 )
            {
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "▶ Play Replay" } ) )
                    _document.playReplay();
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "PlayReplayTip" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "⏮ Step Back" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "⏮ Step Back" } ) && currentFrame > 0 )
                    _document.seekReplay( currentFrame - 1 );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StepBackTip" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( "⏭ Step Forward (1 Frame)" ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "⏭ Step Forward (1 Frame)" } ) )
                    _document.seekReplay( currentFrame + 1 );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "StepForwardTip" ) );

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

        ViewportInputOverlay& config = InputMapViewModel::editViewportOverlay();

        bool bEnabled = ( config._bEnabled == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "EnableViewportOnScreenHUDOverlay" ), &bEnabled } ) )
            config._bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayEnableTip" ) );

        ImGui::Separator();

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "ScreenAnchorPosition" ) );
        (void)EditorWidgets::comboEnum( SW_WIDGET_ID( "##ScreenAnchorPosition" ), config._position );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayAnchorTip" ) );

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "HUDOpacity" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##HUDOpacity" ), &config._opacity, 0.1f, 1.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayOpacityTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "HUDScale" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##HUDScale" ), &config._scale, 0.5f, 2.0f );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayScaleTip" ) );

        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "VisibleHUDElements" ) );

        bool bStick = ( config._bShowStick == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Show2DStickTriggerGauges" ), &bStick } ) )
            config._bShowStick = bStick ? SW_TRUE : SW_FALSE;

        bool bButtons = ( config._bShowButtons == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "ShowFaceButtonsABXY" ), &bButtons } ) )
            config._bShowButtons = bButtons ? SW_TRUE : SW_FALSE;

        bool bShowHistory = ( config._bShowCommandHistory == SW_TRUE );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "ShowLiveActionTriggerStream" ), &bShowHistory } ) )
            config._bShowCommandHistory = bShowHistory ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInputMap", "OverlayHistoryTip" ) );
    }

    bool InputMapPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return InputMapViewModel::isDocumentPath( assetPath );
    }

    ToolAssetLoadResult InputMapPanel::loadDocument( string_view path )
    {
        return _document.loadDocument( path ); // 실패는 모델이 알리고 편집 중인 바인딩은 그대로다
    }

    string InputMapPanel::getDefaultDocumentPath() const
    {
        return InputMapViewModel::getDefaultDocument();
    }

    string InputMapPanel::captureDocumentText() const
    {
        return _document.captureText( getLoadedAssetPath() );
    }

    void InputMapPanel::applyDocumentText( string_view text )
    {
        (void)_document.applyText( getLoadedAssetPath(), text ); // 읽지 못하면 모델이 파일에서 다시 읽고 이유를 남겼다
    }

    bool InputMapPanel::saveDocument( AssetWriter& writer )
    {
        return _document.saveDocument( writer, getLoadedAssetPath() );
    }
} // namespace sw::editor
