#include "pch.h"

#include "Editor/Panels/Config/UserSettings/UserSettingsPanel.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/ReflectedValue.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kUserSettingsPanelNameColumnWidth = 240.0f; ///< 논리 px

        /// 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄). 85 칸은 범주 탭 아홉 개 중 뒤쪽(debug)을 스크롤 화살표 뒤로 숨겨 엔진 범주가 한 줄에 드는 폭으로 연다.
        constexpr EditorTextExtent kUserSettingsPanelInitialSize = EditorTextExtent::ofText( 125.0f, 28.0f );
    } // namespace

    SW_EDITOR_PANEL( UserSettingsPanel, "User Settings", "Edits the options a player changes in the game (video, audio, input)", EditorPanelCategory::Config, 390, SW_EDITOR_ICON_NAME( "User" ) );

    UserSettingsPanel::UserSettingsPanel()
        : EditorPanel( EditorPanelOpenState::Closed, kUserSettingsPanelInitialSize ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
        , _listRow{}
        , _listChoice{}
        , _selectedCategory{}
    {
        _selectedCategory.select( 0 ); // 탭을 그리기 전에도 첫 범주다
    }

    void UserSettingsPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        if ( _viewState._listCategory.empty() )
        {
            drawEmptyState( SW_LOCKEY( "EditorSettings", "UserSettingsNotLoaded" ) );
            return;
        }
        drawToolbar();
        ImGui::Separator();

        // 범주는 데이터(스키마)라 늘 수 있다. 폭을 넘긴 탭도 목록 단추로 고를 수 있게 한다(언리얼 탭 넘침 목록과 같다).
        const EditorWidgets::ScopedTab tabBar = EditorWidgets::beginTabBar( "##UserSettingsTabs", ImGuiTabBarFlags_TabListPopupButton );
        if ( tabBar.isOpen() == false )
            return;
        for ( uint32 categoryIndex = 0; categoryIndex < static_cast<uint32>( _viewState._listCategory.size() ); ++categoryIndex )
        {
            const UserSettingsViewState::CategoryRow& category = _viewState._listCategory[categoryIndex];
            // 이름은 게임 옵션 메뉴와 같은 데이터(스키마의 `text` 현지화 키)다. id 는 탭 ID 로 남는다.
            StringBuilder<constant::buffer::kMax256> tabLabel;
            tabLabel.appendFormat( "%####%#", category._label.c_str(), category._id.c_str() );
            const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( tabLabel.c_str() );
            EditorAutomationTags::recordFormat( "userSettings.tab.%#", category._id.c_str() );
            if ( tab.isOpen() == false )
                continue;
            _selectedCategory.select( static_cast<int32>( categoryIndex ) );
            if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##UserSettingsTable", {
                                                                                                       EditorWidgets::TableColumn::fixed( "Setting", EditorWidth::px( EditorPx{ kUserSettingsPanelNameColumnWidth }
                                                                                                          ) ),
                                                                                                       { "Value", ImGuiTableColumnFlags_WidthStretch }
            },
                                                                            ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY ) )
            {
                _viewModel.collectRows( category._id, _listRow );
                for ( const UserSettingsRow& row : _listRow )
                {
                    drawUserSettingsRow( row );
                }
            }
        }
    }

    void UserSettingsPanel::drawToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _viewState._bPending == false );
                if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Apply" ) } ) )
                    _viewModel.applyPending();
                EditorAutomationTags::record( "userSettings.apply" );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Revert" ) } ) )
                    _viewModel.revertPending();
                EditorAutomationTags::record( "userSettings.revert" );
            }

            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ResetTab" ) } ) && _selectedCategory.isActiveInRange( _viewState._listCategory.size() ) )
                _viewModel.resetCategory( _viewState._listCategory[static_cast<size_t>( _selectedCategory.get() )]._id );
            EditorAutomationTags::record( "userSettings.resetTab" );

            if ( _viewState._bRestartRequired )
            {
                ImGui::SameLine();
                EditorWidgets::drawPanelStatus( SW_LOCKEY( "EdWidget", "RestartRequired" ) );
            }
            if ( _viewState._status.empty() == false )
            {
                ImGui::SameLine();
                EditorWidgets::drawPanelStatus( _viewState._status.c_str() );
            }
        }

        // 화면 방식 · 해상도 확인. 게임 메뉴의 "이 화면을 유지할까요? N 초" 대화상자에 해당한다.
        if ( _viewState._bAwaitingConfirm )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "KeepDisplaySettings", TextArgumentList().addInteger( "seconds", MathUtil::roundToInt<int64>( _viewState._confirmSecondsLeft ) ) ).c_str() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Keep" ) } ) )
                _viewModel.confirmDisplayChange();
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "RevertNow" ) } ) )
                _viewModel.revertDisplayChangeNow();
        }
    }

    void UserSettingsPanel::drawUserSettingsRow( const UserSettingsRow& row )
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted( row._label.c_str() );
        EditorWidgets::drawTooltip( row._description.empty() ? row._id.c_str() : row._description.c_str() );
        if ( row._bPending )
        {
            ImGui::SameLine();
            ImGui::TextUnformatted( "*" );
        }

        ImGui::TableNextColumn();
        const ScopedEditorID idScope( row._id.c_str() );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( row._bEnabled == false );
            EditorWidth::fill().applyToNextItem();
            // 위젯은 설정 성질 표(`getTypeTraits`)가 고른다. 채우는 칸은 `UserSettingsViewModel` 이 같은 표로 가른다.
            const UserSettingsSchema::SettingTypeTraits& traits  = UserSettingsSchema::getTypeTraits( row._type );
            const bool                                   bNumber = traits._valueType == ReflectBuiltinType::Number;
            if ( traits._valueType == ReflectBuiltinType::Bool )
            {
                bool bValue = row._bBoolValue;
                if ( row._bTypedValue && EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##value", &bValue } ) )
                    _viewModel.setPendingBool( row._id, bValue );
            }
            else if ( bNumber && traits._bInteger )
            {
                int32 number = row._intValue;
                if ( row._bTypedValue && EditorWidgets::sliderInt( SW_WIDGET_ID( "##value" ), &number, static_cast<int32>( row._minValue ), static_cast<int32>( row._maxValue ) ) )
                    _viewModel.setPendingInt( row._id, number );
            }
            else if ( bNumber )
            {
                float32    number   = row._floatValue;
                const bool bChanged = row._bTypedValue &&
                                      EditorWidgets::sliderFloat( SW_WIDGET_ID( "##value" ), &number, static_cast<float32>( row._minValue ), static_cast<float32>( row._maxValue ), "%.2f" );
                if ( bChanged )
                    _viewModel.setPendingFloat( row._id, number );
            }
            else if ( traits._bChoices )
            {
                if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##value", row._valueLabel.c_str() ) )
                {
                    if ( ImGui::IsWindowAppearing() )
                        _viewModel.collectChoices( row._id, _listChoice );
                    for ( const UserSettingsChoiceRow& choice : _listChoice )
                    {
                        const ScopedEditorID choiceScope( choice._value.c_str() );
                        if ( EditorWidgets::drawSelectable( { choice._label.c_str(), choice._value == row._value } ) )
                            _viewModel.setPendingText( row._id, choice._value );
                    }
                }
            }
            else if ( row._type == UserSettingType::KeyBinding )
            {
                // 키를 눌러 받는 창은 게임 메뉴의 일이다. 여기서는 슬롯 글(`Key.Space`)을 적고 겹치면 맞바꾼다.
                ImGui::TextUnformatted( row._glyph.c_str() );
                ImGui::SameLine();
                string text = row._value;
                if ( EditorWidgets::drawTextField( "##slot", text ) )
                    _viewModel.setPendingBinding( row._id, text );
            }
            else
            {
                string text = row._value;
                if ( EditorWidgets::drawTextField( "##value", text ) )
                    _viewModel.setPendingText( row._id, text );
            }

            EditorAutomationTags::recordFormat( "userSettings.value.%#", row._id.c_str() ); // 값 칸(종류별 위젯)의 자리
        }
    }
} // namespace sw::editor
