#include "pch.h"

#include "Editor/Panels/UserSettings/UserSettingsPanel.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/UserSettings/Model/UserSettingsViewModel.h"

#include "Engine/Input/IInputDevice.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct UserSettingsPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 125.0f, 28.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /** @brief 스키마의 현지화 키(`text`)가 가리키는 이름입니다. 키가 없는 항목은 id 를 그대로 보인다(게임 옵션 메뉴와 같은 규칙 — `OptionsMenuScreen`). */
            static const utf8* resolveText( const string& textKey, const hashed_string& id ) { return textKey.empty() ? id.c_str() : LocalizedText::find( textKey, textKey.c_str() ); }
            static const utf8* resolveText( const string& textKey, const string& value ) { return textKey.empty() ? value.c_str() : LocalizedText::find( textKey, textKey.c_str() ); }

            /** @brief 적용 · 되돌리기를 기다리는 보류 값이 있으면 1 입니다(감시 값 `Editor.UserSettingsPending`). 설정 매니저가 없으면 값을 내지 않는다. */
            [[nodiscard]] static bool readPending( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UserSettingsSubsystem* pUserSettings = UserSettingsViewModel::findUserSettings();
                if ( pUserSettings == nullptr )
                    return false;
                outValue = pUserSettings->hasPendingChanges() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( UserSettingsPanel, UserSettingsPanel::kPanelID, EditorPanelCategory::Tool, 1900 );
    SW_AUTOMATION_WATCH( editorUserSettingsPending, "Editor.UserSettingsPending", "1 while user settings hold pending values that Apply or Revert has not settled",
                         &UserSettingsPanelInternal::readPending, Simulation );

    UserSettingsPanel::UserSettingsPanel()
        : EditorPanel( EditorPanelOpenState::Closed, UserSettingsPanelInternal::kInitialSize ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _selectedCategory{}
        , _lastRejectedCount{ 0 }
    {
        _selectedCategory.select( 0 ); // 탭을 그리기 전에도 첫 범주다
    }

    void UserSettingsPanel::drawContent()
    {
        UserSettingsSubsystem& userSettings = UserSettingsViewModel::getUserSettings();
        if ( userSettings.getCategories().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSettings", "UserSettingsNotLoaded" ) );
            return;
        }
        drawToolbar( userSettings );
        ImGui::Separator();

        const vector<UserSettingCategoryDef>& listCategory = userSettings.getCategories();
        // 범주는 데이터(스키마)라 늘 수 있다 — 폭을 넘긴 탭도 목록 단추로 고를 수 있게 한다(언리얼 탭 넘침 목록과 같다).
        const EditorTabScope tabBar = EditorWidgets::beginTabBar( "##UserSettingsTabs", ImGuiTabBarFlags_TabListPopupButton );
        if ( tabBar.isOpen() == false )
            return;
        vector<const UserSettingDef*> listDef;
        for ( uint32 categoryIndex = 0; categoryIndex < static_cast<uint32>( listCategory.size() ); ++categoryIndex )
        {
            const UserSettingCategoryDef& category = listCategory[categoryIndex];
            // 이름은 게임 옵션 메뉴와 같은 데이터(스키마의 `text` 현지화 키)다 — 예전에는 id(`display`)를 그대로 보였다. id 는 탭 ID 로 남는다.
            StringBuilder<constant::buffer::kMax256> tabLabel;
            tabLabel.appendFormat( "%####%#", getCategoryLabel( category ), category._id.c_str() );
            const EditorTabScope tab = EditorWidgets::beginTabItem( tabLabel.c_str() );
            EditorAutomationMarks::recordFormat( "userSettings.tab.%#", category._id.c_str() );
            if ( tab.isOpen() == false )
                continue;
            _selectedCategory.select( static_cast<int32>( categoryIndex ) );
            userSettings.collectSettings( category._id, listDef );
            if ( const EditorTableScope table = EditorWidgets::beginTable( "##UserSettingsTable", {
                                                                                                      EditorTableColumn::fixed( "Setting", EditorWidth::px( EditorPx{ 240.0f }
                                                                                                         ) ),
                                                                                                      { "Value", ImGuiTableColumnFlags_WidthStretch }
            },
                                                                           ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY ) )
            {
                for ( const UserSettingDef* pDef : listDef )
                {
                    drawUserSettingsRow( userSettings, *pDef );
                }
            }
        }
    }

    void UserSettingsPanel::drawToolbar( UserSettingsSubsystem& userSettings )
    {
        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##UserSettingsToolbar" ) )
        {
            const bool bPending = userSettings.hasPendingChanges();
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bPending == false );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Apply" ) } ) )
                    _lastRejectedCount = userSettings.applyPending()._failedCount; // 저장 실패 · 거절된 설정 이름은 매니저가 경고로 남긴다
                EditorAutomationMarks::record( "userSettings.apply" );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Revert" ) ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Revert" ) } ) )
                {
                    userSettings.revertPending();
                    _lastRejectedCount = 0; // 거절 수는 지난 Apply 의 것이다 — 되돌린 뒤에 남기면 지금 값이 거절된 것처럼 보인다
                }
                EditorAutomationMarks::record( "userSettings.revert" );
            }

            ImGui::SameLine();
            const vector<UserSettingCategoryDef>& listCategory = userSettings.getCategories();
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ResetTab" ) } ) && _selectedCategory.isIn( listCategory.size() ) )
            {
                userSettings.resetCategoryToDefaults( listCategory[static_cast<size_t>( _selectedCategory.get() )]._id );
                _lastRejectedCount = 0;
            }
            EditorAutomationMarks::record( "userSettings.resetTab" );

            if ( userSettings.isRestartRequired() )
            {
                ImGui::SameLine();
                EditorWidgets::drawPanelStatus( SW_LOCKEY( "EdWidget", "RestartRequired" ) );
            }
            if ( _lastRejectedCount > 0 )
            {
                StringBuilder<constant::buffer::kMax64> status;
                status.appendFormat( "%# setting(s) rejected - see the log", _lastRejectedCount );
                ImGui::SameLine();
                EditorWidgets::drawPanelStatus( status.c_str() );
            }
        }

        // 화면 방식 · 해상도 확인 — 게임 메뉴의 "이 화면을 유지할까요? N 초" 대화상자에 해당한다.
        if ( userSettings.isAwaitingConfirm() )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "KeepDisplaySettings", TextArgumentList().addInteger( "seconds", MathUtil::roundToInt<int64>( userSettings.getConfirmSecondsLeft() ) ) ).c_str() );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Keep" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Keep" ) } ) )
                userSettings.confirmChanges();
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "RevertNow" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RevertNow" ) } ) )
                userSettings.update( RealSeconds{ userSettings.getConfirmSecondsLeft() } );
        }
    }

    const utf8* UserSettingsPanel::getCategoryLabel( const UserSettingCategoryDef& category )
    {
        return UserSettingsPanelInternal::resolveText( category._textKey, category._id );
    }

    void UserSettingsPanel::drawUserSettingsRow( UserSettingsSubsystem& userSettings, const UserSettingDef& def )
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const bool bPending = userSettings.isPending( def._id );
        ImGui::TextUnformatted( UserSettingsPanelInternal::resolveText( def._textKey, def._id ) ); // 예전에는 키(`display.windowMode`)
        EditorWidgets::drawTooltip( def._id.c_str() );
        if ( bPending )
        {
            ImGui::SameLine();
            ImGui::TextUnformatted( "*" );
        }
        if ( def._descriptionKey.empty() == false )
            EditorWidgets::drawTooltip( def._descriptionKey.c_str() );

        ImGui::TableNextColumn();
        const EditorIDScope idScope( def._id.c_str() );
        const bool          bEnabled = userSettings.isSettingEnabled( def._id );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bEnabled == false );

            const string value( userSettings.getValue( def._id ) );
            EditorWidth::fill().applyToNextItem();
            switch ( def._type )
            {
                // 아래 세 칸의 핸들은 스키마에서 꺼낸 정의(`def`)로 풀어 언제나 풀린다 — 못 풀면 `resolveKey` 가 오류를 남기고 칸을 그리지 않는다.
                case UserSettingKind::Bool:
                {
                    const optional<UserSettingKey<bool>> key = userSettings.resolveKey<bool>( def._id );
                    if ( key.has_value() == false )
                        break;
                    bool bValue = userSettings.getBoolValue( *key );
                    if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##value", &bValue } ) )
                        (void)userSettings.setPendingBoolValue( def._id, bValue );
                    break;
                }
                case UserSettingKind::Int:
                {
                    const optional<UserSettingKey<int32>> key = userSettings.resolveKey<int32>( def._id );
                    if ( key.has_value() == false )
                        break;
                    int32 number = userSettings.getIntValue( *key );
                    if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##value" ), &number, static_cast<int32>( def._minValue ), static_cast<int32>( def._maxValue ) ) )
                        (void)userSettings.setPendingIntValue( def._id, number );
                    break;
                }
                case UserSettingKind::Float:
                {
                    const optional<UserSettingKey<float32>> key = userSettings.resolveKey<float32>( def._id );
                    if ( key.has_value() == false )
                        break;
                    float32 number = userSettings.getFloatValue( *key );
                    if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##value" ), &number, static_cast<float32>( def._minValue ), static_cast<float32>( def._maxValue ), "%.2f" ) )
                        (void)userSettings.setPendingFloatValue( def._id, number );
                    break;
                }
                case UserSettingKind::Enum:
                {
                    vector<UserSettingOption> listOption;
                    userSettings.collectChoices( def._id, listOption );
                    // 선택지도 스키마의 현지화 이름(`Borderless`)으로 보인다 — 예전에는 저장 값(`borderless`)이었다. 저장 · 비교는 값으로 한다.
                    const utf8* pPreview = value.empty() ? "(default)" : value.c_str();
                    for ( const UserSettingOption& option : listOption )
                    {
                        if ( option._value == value )
                            pPreview = UserSettingsPanelInternal::resolveText( option._textKey, option._value );
                    }
                    if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##value", pPreview ) )
                    {
                        for ( const UserSettingOption& option : listOption )
                        {
                            const EditorIDScope idScope2( option._value.c_str() );
                            if ( EditorWidgets::drawSelectable( { UserSettingsPanelInternal::resolveText( option._textKey, option._value ), option._value == value } ) )
                                (void)userSettings.setPendingValue( def._id, option._value );
                        }
                    }
                    break;
                }
                case UserSettingKind::KeyBinding:
                {
                    // 키를 눌러 받는 창은 게임 메뉴의 일이다. 여기서는 슬롯 글(`Key.Space`)을 적고 겹치면 맞바꾼다.
                    const string glyph = userSettings.getBindingGlyph( def._id, InputGlyphStyle::KeyboardMouse );
                    ImGui::TextUnformatted( glyph.c_str() );
                    ImGui::SameLine();
                    string text = value;
                    if ( EditorWidgets::drawTextField( "##slot", text ) )
                        (void)userSettings.setPendingBinding( def._id, text, UserSettingBindingPolicy::Swap );
                    break;
                }
                case UserSettingKind::String:
                {
                    string text = value;
                    if ( EditorWidgets::drawTextField( "##value", text ) )
                        (void)userSettings.setPendingValue( def._id, text );
                    break;
                }
                case UserSettingKind::Count:
                {
                    break;
                }
            }

            EditorAutomationMarks::recordFormat( "userSettings.value.%#", def._id.c_str() ); // 값 칸(종류별 위젯)의 자리
        }
    }
} // namespace sw::editor
