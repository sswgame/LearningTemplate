#include "pch.h"

#include "Editor/Panels/GlobalVariables/GlobalVariablesPanel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Input/EditorSelfTestInput.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/PropertyEditorMetadata.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct GlobalVariablesPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 91.0f, 25.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr Color           kPinnedText{ 1.0f, 0.85f, 0.2f, 1.0f };

            /**
             * @brief 모듈별 그룹 테이블의 플래그입니다. 스크롤(ScrollY)이 없으므로 행 수만큼만 차지합니다.
             * @details ScrollY 테이블에 바깥 높이 0 을 주면 ImGui 는 남은 높이를 모두 준다. 그러면 첫 그룹이 패널을 다 차지해 다음 모듈은 바깥을 한참
             *          스크롤해야 보인다. 스크롤은 패널(바깥 창)이 한다. 평면 테이블만 ScrollY 로 남은 높이를 채운다.
             */
            static constexpr ImGuiTableFlags kGroupedTableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable;

            /**
             * @brief 변수 테이블의 틀을 엽니다. 핀, 이름, 타입, 값, 리셋 다섯 열은 고정 섹션과 본문(모듈별, 평면)이 같습니다.
             * @return 표 범위입니다. 열렸으면 범위 끝에서 닫힌다.
             */
            static EditorTableScope beginVariableTable( const utf8* pID, ImGuiTableFlags flags, float32 outerHeight )
            {
                return EditorWidgets::beginHeaderTable( pID,
                                                        {
                                                            { "Pin", ImGuiTableColumnFlags_WidthFixed, 30.0f },
                                                            { "Name", ImGuiTableColumnFlags_WidthFixed, 180.0f },
                                                            { "Type", ImGuiTableColumnFlags_WidthFixed, 60.0f },
                                                            { "Value", ImGuiTableColumnFlags_WidthStretch },
                                                            { "Reset", ImGuiTableColumnFlags_WidthFixed, 50.0f }
                },
                                                        flags, ImVec2( 0.0f, outerHeight ) );
            }

            static bool drawBooleanWidget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                bool bVal = info.getValue<bool>();
                if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##val", &bVal } ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<bool>( bVal );
                return true;
            }

            static bool drawInt32Widget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                int32 iVal = info.getValue<int32>();
                if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##val" ), &iVal ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<int32>( iVal );
                return true;
            }

            static bool drawFloatWidget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                float32 fVal = info.getValue<float32>();
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##val" ), &fVal, 0.1f ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<float32>( fVal );
                return true;
            }

            static bool drawStringWidget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                string strVal = info.getValueAsString();
                if ( EditorWidgets::drawTextField( "##val", strVal ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<string_view>( strVal.c_str() );
                return true;
            }

            /** @brief 비밀 값은 가린 글만 보인다. 값은 명령줄 · 콘솔로 준다(칸에서 고치면 가린 글에 이어 쓰게 된다). */
            static bool drawSecretWidget( GlobalVariablesViewModel& /*model*/, GlobalVariableInfo& info )
            {
                ImGui::TextUnformatted( info.getValueAsString().c_str() );
                return false;
            }

            /** @brief 리플렉션 enum 테이블이 있으면 열거자 콤보, 없으면 정수 드래그입니다. */
            static bool drawEnumWidget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                const int32     currentVal = info.getValue<int32>();
                const EnumInfo* pEnumInfo  = GlobalVariablesViewModel::findEnumInfo( info._enumType );
                if ( pEnumInfo == nullptr || pEnumInfo->_listEnumerator.empty() )
                    return drawInt32Widget( model, info );

                bool        bChanged{ false };
                const utf8* pName    = GlobalVariablesViewModel::findEnumName( info._enumType, currentVal );
                const utf8* pPreview = ( pName != nullptr ) ? pName : "<Unknown>";
                if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##val", pPreview ) )
                {
                    for ( const EnumeratorInfo& enumerator : pEnumInfo->_listEnumerator ) // 선언 순서, `Count` 표식 제외
                    {
                        const EnumeratorEditorMetadata& display = pEnumInfo->findEnumeratorEditorMetadata( enumerator._name );
                        if ( display._bHidden != SW_FALSE )
                            continue;
                        const int32 val32     = static_cast<int32>( enumerator._value );
                        const utf8* name      = display._displayName.empty() ? enumerator._name.toString().data() : LocalizedText::findEnum( pEnumInfo, enumerator._value );
                        const bool  bSelected = ( val32 == currentVal );
                        if ( EditorWidgets::drawSelectable( { name, bSelected } ) )
                        {
                            model.beginEdit( info._name );
                            info.setValue<int32>( val32 );
                            bChanged = true;
                        }
                        if ( bSelected )
                            ImGui::SetItemDefaultFocus();
                    }
                }
                return bChanged;
            }

            /** @brief 값 위젯 테이블의 행입니다. 값을 바꿨으면 true 를 반환합니다. */
            struct WidgetRow
            {
                bool ( *_draw )( GlobalVariablesViewModel& model, GlobalVariableInfo& info );
            };

            /**
             * @brief 타입별 값 위젯 테이블입니다. 행 순서는 `GlobalVariableType` 열거자 순서이며, 새 타입은 여기 행 하나를 더합니다.
             * @details Core 는 에디터를 모르므로 위젯은 에디터가 자기 테이블로 가집니다(Core 의 처리 테이블과 같은 열거자로 고른다).
             */
            static constexpr auto kArrWidgetRow = makeKeyedEnumTable<GlobalVariableType, WidgetRow>( {
                { GlobalVariableType::Boolean, { &drawBooleanWidget }},
                {   GlobalVariableType::Int32,   { &drawInt32Widget }},
                {   GlobalVariableType::Float,   { &drawFloatWidget }},
                {  GlobalVariableType::String,  { &drawStringWidget }},
                {    GlobalVariableType::Enum,    { &drawEnumWidget }},
                {GlobalVariableType::DiskPath,  { &drawStringWidget }},
                // 글 칸이다 - 받을 때 절대화는 `setValue<string_view>` 가 한다
                {  GlobalVariableType::Secret,  { &drawSecretWidget }},
            } );

            static bool drawVariableWidget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                ImGui::SetNextItemWidth( -1.0f );
                if ( info._pData == nullptr )
                {
                    ImGui::TextDisabled( "(null data)" );
                    return false;
                }
                // 등록이 범위 밖 타입을 거절하므로 인덱스는 늘 행 안이다.
                return kArrWidgetRow[info._type]._draw( model, info );
            }
        };
    } // namespace

    /** @brief 변수 목록 테이블의 공통 플래그입니다. */
    constexpr ImGuiTableFlags kGlobalVarTableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                                     ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;

} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( GlobalVariablesPanel, GlobalVariablesPanel::kPanelID, EditorPanelCategory::Tool, 800 );

    GlobalVariablesPanel::GlobalVariablesPanel()
        : EditorStateDocumentPanel( GlobalVariablesPanelInternal::kInitialSize )
        , _model{ getStateHistory() }
        , _searchFilter{}
        , _presetNameBuf{}
        , _bGroupByModule{ true }
    {
    }

    bool GlobalVariablesPanel::saveDocument( AssetWriter& writer )
    {
        return GlobalVariablesViewModel::saveSessionPreset( writer );
    }

    void GlobalVariablesPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        GlobalVariablesViewModel::collectFilesToSave( outListPath );
    }

    void GlobalVariablesPanel::revertDocument()
    {
        _model.revertToDefault();
    }

    void GlobalVariablesPanel::markSessionDirty()
    {
        markDocumentDirty();
    }

    void GlobalVariablesPanel::drawContent()
    {
        _model.flushEdit( EditorWidgets::getEditInteraction() ); // 놓은 편집을 한 단계로 올린다
        if ( _model.takeUndoMoved() )
            markSessionDirty();
        drawVariableToolbar(); // 관리자는 ViewModel 이 찾는다 — 이 창은 변수 줄 값과 명령만 본다

        // 2) 변수 목록 — 등록 세대나 검색 글이 바뀐 프레임에만 다시 짓는다.
        const vector<GlobalVariableInfo*>& listFiltered = _model.refreshVariableList( _searchFilter.c_str() );

        EditorWidgets::drawCountLabel( static_cast<uint32>( listFiltered.size() ), _model.getTotalVariableCount(), SW_LOCKEY( "EdWidget", "Variables" ) );

        drawPinnedSection();

        // 필터에 걸러져서 0건인 것과 애초에 없는 것은 다르게 안내한다.
        if ( listFiltered.empty() )
        {
            const EditorListFilter filter{ _searchFilter.c_str() };
            if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSettings", "NoGlobalVariables" ) );
            return;
        }

        drawVariableTable( listFiltered );
    }

    void GlobalVariablesPanel::drawVariableToolbar()
    {
        // 1) 상단 툴바. 검색, 모듈 그룹화, 기본값 리셋, 프리셋 메뉴가 있다
        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##GvToolbar" ) )
        {
            EditorWidgets::drawSearchField( "##GvSearch", _searchFilter, SW_LOCKEY( "EditorSettings", "FilterVariablesHint" ), 200.0f, true, "globalVariables.search" );

            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "GroupByModule" ) ) );
            (void)EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "GroupByModule" ), &_bGroupByModule } );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "GroupByModule" ) );

            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "ResetAll" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ResetAll" ) } ) )
            {
                _model.resetAllToDefault();
                markSessionDirty();
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ResetAllVariables" ) );

            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "SaveSession" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "SaveSession" ) } ) )
                (void)trySaveDirtyDocument(); // 실패는 저장이 알리고 dirty 가 남는다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "SaveSession" ) );

            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Presets" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Presets" ) } ) )
                EditorInputGUI::openPopup( "##GvPresetsPopup" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "Presets" ) );

            drawPresetsPopup();
        }

        ImGui::Separator();
    }

    void GlobalVariablesPanel::drawPresetsPopup()
    {
        const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##GvPresetsPopup" );
        if ( popupScope.isOpen() == false )
            return;

        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "GlobalVariablePresets" ) );
        ImGui::Separator();

        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##PresetNameInput" ), SW_LOCKEY( "EditorSettings", "PresetNameHint" ), _presetNameBuf.data(),
                                          _presetNameBuf.capacity() );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Save" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) && _model.savePreset( _presetNameBuf.c_str() ) )
            _presetNameBuf.clear();

        ImGui::Separator();
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "SavedPresets" ) );

        if ( _model.pollPresetFiles() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorSettings", "ScanningPresets" ) );
        }
        else if ( _model.getPresetFiles().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSettings", "NoPresets" ) );
        }
        else
        {
            for ( const DiskPath& presetFile : _model.getPresetFiles() )
            {
                const string displayName = GlobalVariablesViewModel::makePresetDisplayName( presetFile.str() );
                if ( EditorWidgets::drawMenuItem( { displayName.c_str() } ) && _model.loadPreset( presetFile ) )
                    markSessionDirty();
            }
        }
    }

    void GlobalVariablesPanel::drawPinnedSection()
    {
        // 3) 핀으로 고정한 즐겨찾기 변수 섹션
        if ( _model.getPinnedVariables().empty() == false )
        {
            if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "PinnedFavorites" ), EditorTreeNodeFlags::DefaultOpen } ) )
            {
                // 고정 섹션은 스크롤하지 않는다. 본문 테이블 위에 통째로 보인다.
                if ( const EditorTableScope table = GlobalVariablesPanelInternal::beginVariableTable(
                         "PinnedGvTable", ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable, 0.0f ) )
                {
                    for ( const string& pinnedName : _model.getPinnedVariables() )
                    {
                        GlobalVariableInfo* pInfo = GlobalVariablesViewModel::findVariable( pinnedName );
                        if ( pInfo != nullptr )
                        {
                            fixed_string<constant::buffer::kMax256> pinnedID;
                            formatstring( pinnedID.data(), pinnedID.capacity(), "Pinned_%#", pInfo->_name );
                            const EditorIDScope idScope( pinnedID.c_str() );
                            drawVariableRow( *pInfo, true );
                        }
                    }
                }
            }
            ImGui::Separator();
        }
    }

    void GlobalVariablesPanel::drawVariableTable( const vector<GlobalVariableInfo*>& listFiltered )
    {
        // 4) 메인 변수 테이블. 모듈별 그룹이거나 평면이다
        if ( _bGroupByModule )
        {
            string currentModule;

            for ( size_t varIndex = 0; varIndex < listFiltered.size(); )
            {
                GlobalVariableInfo* pInfo      = listFiltered[varIndex];
                const string&       moduleName = pInfo->_moduleName.empty() ? "Global / Core" : pInfo->_moduleName;

                if ( moduleName != currentModule )
                    currentModule = moduleName;

                const EditorTreeNodeScope moduleHeader      = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, currentModule.c_str(), EditorTreeNodeFlags::DefaultOpen } );
                const bool                bModuleHeaderOpen = moduleHeader.isOpen();

                size_t rangeEnd = varIndex;
                while ( rangeEnd < listFiltered.size() )
                {
                    const string& rowModule = listFiltered[rangeEnd]->_moduleName.empty()
                                                ? "Global / Core"
                                                : listFiltered[rangeEnd]->_moduleName;
                    if ( rowModule != currentModule )
                        break;
                    ++rangeEnd;
                }

                if ( bModuleHeaderOpen )
                {
                    fixed_string<constant::buffer::kMax256> tableID;
                    formatstring( tableID.data(), tableID.capacity(), "GvTable_%#", currentModule );
                    if ( const EditorTableScope table = GlobalVariablesPanelInternal::beginVariableTable( tableID.c_str(), GlobalVariablesPanelInternal::kGroupedTableFlags, 0.0f ) )
                    {
                        EditorVirtualList virtualList( static_cast<int32>( rangeEnd - varIndex ) ); // 모듈 하나의 변수 줄 — 보이는 줄만 그린다
                        while ( virtualList.step() )
                        {
                            for ( int32 rowOffset = virtualList.getBegin(); rowOffset < virtualList.getEnd(); ++rowOffset )
                            {
                                GlobalVariableInfo& info = *listFiltered[varIndex + static_cast<size_t>( rowOffset )];
                                const EditorIDScope idScope( info._name.c_str() );
                                drawVariableRow( info, true );
                            }
                        }
                    }
                }

                varIndex = rangeEnd;
            }
        }
        else
        {
            if ( const EditorTableScope table = GlobalVariablesPanelInternal::beginVariableTable( "GlobalVarsTable", kGlobalVarTableFlags, -1.0f ) )
            {
                EditorVirtualList virtualList( static_cast<int32>( listFiltered.size() ) ); // 등록된 전역 변수 전부 — 보이는 줄만 그린다
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        GlobalVariableInfo& info = *listFiltered[static_cast<size_t>( rowIndex )];
                        const EditorIDScope idScope( info._name.c_str() );
                        drawVariableRow( info, true );
                    }
                }
            }
        }
    }

    void GlobalVariablesPanel::drawVariableRow( GlobalVariableInfo& info, bool bShowPin )
    {
        ImGui::TableNextRow();

        // Pin 컬럼
        ImGui::TableNextColumn();
        if ( bShowPin )
        {
            const bool bPinned = _model.isPinned( info._name );
            {
                EditorStyleScope textColor;
                if ( bPinned )
                    textColor.push( EditorStyleColor{ ImGuiCol_Text, GlobalVariablesPanelInternal::kPinnedText } );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, bPinned ? "*" : "-" } ) )
                    _model.requestTogglePin( info._name ); // 핀 섹션이 핀 집합을 도는 중일 수 있어 다음 프레임에 적용한다
            }

            EditorWidgets::drawTooltip( bPinned ? SW_LOCKEY( "EditorSettings", "UnpinVariable" ) : SW_LOCKEY( "EditorSettings", "PinVariable" ) );
        }

        // Name 컬럼 (툴팁 표시)
        ImGui::TableNextColumn();
        ImGui::TextUnformatted( info._name.c_str() );
        if ( ImGui::IsItemHovered() )
        {
            const utf8*  pDescription    = info._description.empty() ? SW_LOCKEY( "EditorSettings", "NoDescription" ) : info._description.c_str();
            const utf8*  pModuleName     = info._moduleName.empty() ? "Core" : info._moduleName.c_str();
            const string descriptionLine = SW_LOCKEYFORMAT( "EditorSettings", "VariableDescription", TextArgumentList().addText( "description", pDescription ) );
            const string moduleLine      = SW_LOCKEYFORMAT( "EditorSettings", "VariableModule", TextArgumentList().addText( "module", pModuleName ) );
            if ( const EditorPopupScope tooltip = EditorInputGUI::beginTooltip() )
            {
                ImGui::TextUnformatted( descriptionLine.c_str() );
                ImGui::TextUnformatted( moduleLine.c_str() );
            }
        }

        // Type 컬럼
        ImGui::TableNextColumn();
        ImGui::TextDisabled( "%s", info.getTypeName().c_str() );

        // Value / Widget 컬럼
        ImGui::TableNextColumn();
        // 값 칸 휠클릭 = 기본값으로(R10) — 아래 Reset 단추와 같은 조건 · 같은 연산이다.
        EditorChromeScope resetGroup    = EditorWidgets::beginResetToDefaultGroup();
        const bool        bValueChanged = GlobalVariablesPanelInternal::drawVariableWidget( _model, info );
        bool              bHovered      = false;
        const bool        bResetByWheel = resetGroup.finishResetToDefaultGroup( info.isAtDefault() == false, bHovered );
        if ( bValueChanged )
        {
            _model.recordEdited( EditorWidgets::getEditInteraction() );
            markSessionDirty();
        }
        EditorSelfTestMarks::recordFormat( "globalVariables.value.%#", info._name.c_str() ); // 시나리오가 그 변수의 값을 바꾼다

        // Reset 컬럼 — 기본값과 다른 줄에만 단추를 둔다(언리얼 디테일의 "기본값으로" 화살표). 모든 줄의 단추는 바뀐 줄을 찾기 어렵게 했다(uiaudit 10).
        ImGui::TableNextColumn();
        if ( info.isAtDefault() == false )
        {
            const bool bResetPressed = EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Reset" ) } );
            if ( bResetPressed || bResetByWheel )
            {
                _model.beginEdit( info._name );
                info.resetToDefault();
                _model.recordEdited( EditInteraction::Commit );
                markSessionDirty();
            }
            EditorSelfTestMarks::recordFormat( "globalVariables.reset.%#", info._name.c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ResetVariable" ) );
        }
    }
} // namespace sw::editor
