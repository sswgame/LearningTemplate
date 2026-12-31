#include "pch.h"

#include "Editor/Panels/Config/GlobalVariables/GlobalVariablesPanel.h"

#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/EnumArray.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumInfo.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 전역 변수 타입 하나의 값 위젯(`draw`)입니다. 값을 바꿨으면 true 를 반환한다. */
        struct GlobalVariableWidgetOps
        {
            template <GlobalVariableType Type>
            struct Of;
        };

        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::Boolean> : GlobalVariableWidgetOps
        {
            static bool draw( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                bool bValue = info.getValue<bool>();
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##val", &bValue } ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<bool>( bValue );
                return true;
            }
        };

        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::Int32> : GlobalVariableWidgetOps
        {
            static bool draw( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                int32 iValue = info.getValue<int32>();
                if ( EditorWidgets::dragInt( SW_WIDGET_ID( "##val" ), &iValue ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<int32>( iValue );
                return true;
            }
        };

        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::Float> : GlobalVariableWidgetOps
        {
            static bool draw( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                float32 fValue = info.getValue<float32>();
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##val" ), &fValue, EditorWidgets::kDefaultDragSpeed ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<float32>( fValue );
                return true;
            }
        };

        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::String> : GlobalVariableWidgetOps
        {
            static bool draw( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                string stringValue = info.getValueAsString();
                if ( EditorWidgets::drawTextField( "##val", stringValue ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<string_view>( stringValue.c_str() );
                return true;
            }
        };

        /** @brief 글 칸이다 - 받을 때 절대화는 `setValue<string_view>` 가 한다. */
        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::DiskPath> : GlobalVariableWidgetOps::Of<GlobalVariableType::String>
        {
        };

        /** @brief 비밀 값은 가린 글만 보인다. 값은 명령줄 · 콘솔로 준다(칸에서 고치면 가린 글에 이어 쓰게 된다). */
        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::Secret> : GlobalVariableWidgetOps
        {
            static bool draw( GlobalVariablesViewModel& /*model*/, GlobalVariableInfo& info )
            {
                ImGui::TextUnformatted( info.getValueAsString().c_str() );
                return false;
            }
        };

        /** @brief 리플렉션 enum 테이블이 있으면 열거자 콤보, 없으면 정수 드래그입니다. */
        template <>
        struct GlobalVariableWidgetOps::Of<GlobalVariableType::Enum> : GlobalVariableWidgetOps
        {
            static bool draw( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                const int32     currentValue = info.getValue<int32>();
                const EnumInfo* pEnumInfo    = GlobalVariablesViewModel::findEnumInfo( info._enumType );
                if ( pEnumInfo == nullptr || pEnumInfo->_listEnumerator.empty() )
                    return Of<GlobalVariableType::Int32>::draw( model, info );

                int64 value = currentValue;
                if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##val" ), pEnumInfo, value ) == false )
                    return false;
                model.beginEdit( info._name );
                info.setValue<int32>( static_cast<int32>( value ) );
                return true;
            }
        };

        struct GlobalVariablesPanelInternal
        {
            static constexpr float32          kPinColumnWidth   = 30.0f; ///< 논리 px
            static constexpr float32          kNameColumnWidth  = 180.0f;
            static constexpr float32          kTypeColumnWidth  = 60.0f;
            static constexpr float32          kResetColumnWidth = 50.0f;
            static constexpr EditorTextExtent kInitialSize      = EditorTextExtent::ofText( 91.0f, 25.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)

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
            static ScopedEditorTable beginVariableTable( const utf8* pID, ImGuiTableFlags flags, float32 outerHeight )
            {
                return EditorWidgets::beginHeaderTable( pID,
                                                        {
                                                            EditorWidgets::TableColumn::fixed( "Pin", EditorWidth::px( EditorPx{ GlobalVariablesPanelInternal::kPinColumnWidth }
                                                               ) ),
                                                            EditorWidgets::TableColumn::fixed( "Name", EditorWidth::px( EditorPx{ GlobalVariablesPanelInternal::kNameColumnWidth }
                                                               ) ),
                                                            EditorWidgets::TableColumn::fixed( "Type", EditorWidth::px( EditorPx{ GlobalVariablesPanelInternal::kTypeColumnWidth }
                                                               ) ),
                                                            { "Value", ImGuiTableColumnFlags_WidthStretch },
                                                            EditorWidgets::TableColumn::fixed( "Reset", EditorWidth::px( EditorPx{ GlobalVariablesPanelInternal::kResetColumnWidth }
                                                               ) )
                },
                                                        flags, EditorSize{ EditorWidth::inherit(), EditorHeight::measured( outerHeight ) } );
            }

            /** @brief 값 위젯 표의 행입니다. 값을 바꿨으면 true 를 반환합니다. */
            struct WidgetRow
            {
                bool ( *_draw )( GlobalVariablesViewModel& model, GlobalVariableInfo& info );
            };

            /** @brief 타입별 값 위젯 표입니다. Core 는 에디터를 모르므로 위젯은 에디터가 특수화(`GlobalVariableWidgetOps::Of`)로 가진다. 새 타입의 특수화가 없으면 컴파일이 멈춘다. */
            static constexpr auto kArrWidgetRow = EnumArray<GlobalVariableType, WidgetRow>::makeEach( []( auto key )
            { return WidgetRow{ &GlobalVariableWidgetOps::Of<decltype( key )::value>::draw }; } );

            static bool drawVariableWidget( GlobalVariablesViewModel& model, GlobalVariableInfo& info )
            {
                EditorWidth::fill().applyToNextItem();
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

    SW_EDITOR_PANEL( GlobalVariablesPanel, "Global Variables", "Searches and edits the engine global variables and their presets", EditorPanelCategory::Config, 80, SW_EDITOR_ICON_NAME( "Sliders" ) );

    GlobalVariablesPanel::GlobalVariablesPanel()
        : EditorStateDocumentPanel( GlobalVariablesPanelInternal::kInitialSize )
        , _model{ getStateHistory() }
        , _bGroupByModule{ SW_TRUE }
        , _searchFilter{}
        , _presetNameBuffer{}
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

    void GlobalVariablesPanel::drawContent()
    {
        _model.flushEdit(); // 놓은 편집을 한 단계로 올린다
        if ( _model.takeUndoMoved() )
            markDocumentDirty();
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
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            constexpr float32 kSearchColumns = 28.0f; ///< 검색 칸의 글자 칸 수
            EditorWidgets::drawSearchField( "##GvSearch", _searchFilter, SW_LOCKEY( "EditorSettings", "FilterVariablesHint" ), EditorWidth::columns( kSearchColumns ), true, "globalVariables.search" );

            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "GroupByModule" ) ) );
            (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "GroupByModule" ) }, _bGroupByModule );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "GroupByModule" ) );

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "ResetAll" ), SW_LOCKEY( "EditorSettings", "ResetAllVariables" ) ) ) )
            {
                _model.resetAllToDefault();
                markDocumentDirty();
            }

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "SaveSession" ), SW_LOCKEY( "EditorSettings", "SaveSession" ) ) ) )
                (void)trySaveDirtyDocument(); // 실패는 저장이 알리고 dirty 가 남는다

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Presets" ), SW_LOCKEY( "EditorSettings", "Presets" ) ) ) )
                EditorInputGUI::openPopup( "##GvPresetsPopup" );

            drawPresetsPopup();
        }

        ImGui::Separator();
    }

    void GlobalVariablesPanel::drawPresetsPopup()
    {
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##GvPresetsPopup" );
        if ( popupScope.isOpen() == false )
            return;

        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "GlobalVariablePresets" ) );
        ImGui::Separator();

        if ( EditorWidgets::drawNameSaveRow( SW_WIDGET_ID( "##PresetNameInput" ), SW_LOCKEY( "EditorSettings", "PresetNameHint" ), _presetNameBuffer ) && _model.savePreset( _presetNameBuffer.c_str() ) )
            _presetNameBuffer.clear();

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
                    markDocumentDirty();
            }
        }
    }

    void GlobalVariablesPanel::drawPinnedSection()
    {
        // 3) 핀으로 고정한 즐겨찾기 변수 섹션
        if ( _model.getPinnedVariables().empty() == false )
        {
            if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "PinnedFavorites" ), EditorTreeNodeFlags::DefaultOpen } ) )
            {
                // 고정 섹션은 스크롤하지 않는다. 본문 테이블 위에 통째로 보인다.
                if ( const ScopedEditorTable table = GlobalVariablesPanelInternal::beginVariableTable(
                         "PinnedGvTable", ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable, 0.0f ) )
                {
                    for ( const string& pinnedName : _model.getPinnedVariables() )
                    {
                        GlobalVariableInfo* pInfo = GlobalVariablesViewModel::findVariable( pinnedName );
                        if ( pInfo != nullptr )
                        {
                            StringBuilder<constant::buffer::kMax256> pinnedID;
                            pinnedID.appendFormat( "Pinned_%#", pInfo->_name );
                            const ScopedEditorID idScope( pinnedID.c_str() );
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
        if ( _bGroupByModule == SW_TRUE )
        {
            for ( const GlobalVariablesViewModel::VariableModuleRange& range : _model.getModuleRanges() ) // 구간은 목록을 지은 때 함께 지었다
            {
                const ScopedEditorTreeNode moduleHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, range._name.c_str(), EditorTreeNodeFlags::DefaultOpen } );
                if ( moduleHeader.isOpen() == false )
                    continue;
                StringBuilder<constant::buffer::kMax256> tableID;
                tableID.appendFormat( "GvTable_%#", range._name );
                if ( const ScopedEditorTable table = GlobalVariablesPanelInternal::beginVariableTable( tableID.c_str(), GlobalVariablesPanelInternal::kGroupedTableFlags, 0.0f ) )
                {
                    EditorVirtualList virtualList( static_cast<int32>( range._end - range._begin ) ); // 모듈 하나의 변수 줄 — 보이는 줄만 그린다
                    while ( virtualList.step() )
                    {
                        for ( int32 rowOffset = virtualList.getBegin(); rowOffset < virtualList.getEnd(); ++rowOffset )
                        {
                            GlobalVariableInfo&  info = *listFiltered[range._begin + static_cast<uint32>( rowOffset )];
                            const ScopedEditorID idScope( info._name.c_str() );
                            drawVariableRow( info, true );
                        }
                    }
                }
            }
        }
        else
        {
            if ( const ScopedEditorTable table = GlobalVariablesPanelInternal::beginVariableTable( "GlobalVarsTable", kGlobalVarTableFlags, -1.0f ) )
            {
                EditorVirtualList virtualList( static_cast<int32>( listFiltered.size() ) ); // 등록된 전역 변수 전부 — 보이는 줄만 그린다
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        GlobalVariableInfo&  info = *listFiltered[static_cast<size_t>( rowIndex )];
                        const ScopedEditorID idScope( info._name.c_str() );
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
                ScopedEditorStyle textColor;
                if ( bPinned )
                    textColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "Highlight" ) } );
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, bPinned ? "*" : "-" } ) )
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
            if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
            {
                ImGui::TextUnformatted( descriptionLine.c_str() );
                ImGui::TextUnformatted( moduleLine.c_str() );
            }
        }

        // Type 컬럼
        ImGui::TableNextColumn();
        ImGui::TextDisabled( "%s", info.getTypeName() );

        // Value / Widget 컬럼
        ImGui::TableNextColumn();
        // 값 칸 휠클릭 = 기본값으로(R10) — 아래 Reset 단추와 같은 조건 · 같은 연산이다.
        ScopedEditorChrome resetGroup    = EditorWidgets::beginResetToDefaultGroup();
        const bool         bValueChanged = GlobalVariablesPanelInternal::drawVariableWidget( _model, info );
        bool               bHovered      = false;
        const bool         bAtDefault    = info.isAtDefault(); // 값 글 둘을 짓고 견주므로 줄마다 한 번만 묻는다(Reset 칸도 쓴다)
        const bool         bResetByWheel = resetGroup.finishResetToDefaultGroup( bAtDefault == false, bHovered );
        if ( bValueChanged )
        {
            _model.recordEdited();
            markDocumentDirty();
        }
        EditorAutomationTags::recordFormat( "globalVariables.value.%#", info._name.c_str() ); // 시나리오가 그 변수의 값을 바꾼다

        // Reset 컬럼 — 기본값과 다른 줄에만 단추를 둔다(언리얼 디테일의 "기본값으로" 화살표). 모든 줄의 단추는 바뀐 줄을 찾기 어렵게 했다(ui_audit 10).
        ImGui::TableNextColumn();
        if ( bAtDefault == false )
        {
            const bool bResetPressed = EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Reset" ) } );
            if ( bResetPressed || bResetByWheel )
            {
                _model.beginEdit( info._name );
                info.resetToDefault();
                _model.recordEdited();
                markDocumentDirty();
            }
            EditorAutomationTags::recordFormat( "globalVariables.reset.%#", info._name.c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ResetVariable" ) );
        }
    }
} // namespace sw::editor
