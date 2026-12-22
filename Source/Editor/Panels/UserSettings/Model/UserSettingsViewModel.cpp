#include "pch.h"

#include "Editor/Panels/UserSettings/Model/UserSettingsViewModel.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    namespace
    {
        struct UserSettingsViewModelInternal
        {
            /** @brief 스키마의 현지화 키(`text`)가 가리키는 이름입니다. 키가 없는 항목은 id 를 그대로 보인다(게임 옵션 메뉴와 같은 규칙, `OptionsMenuScreen`). */
            static const utf8* resolveText( const string& textKey, const hashed_string& id ) { return textKey.empty() ? id.c_str() : LocalizedText::find( textKey, textKey.c_str() ); }
            static const utf8* resolveText( const string& textKey, const string& value ) { return textKey.empty() ? value.c_str() : LocalizedText::find( textKey, textKey.c_str() ); }

            /** @brief 보류를 받지 못한 까닭입니다. 받은 결과(Accepted · Clamped · Unchanged)는 nullptr 입니다. */
            static const utf8* findFailureReason( UserSettingSetResult result )
            {
                switch ( result )
                {
                    case UserSettingSetResult::Accepted:
                    case UserSettingSetResult::Clamped:
                    case UserSettingSetResult::Unchanged:
                        return nullptr;
                    case UserSettingSetResult::Rejected:
                        return "value rejected";
                    case UserSettingSetResult::Unknown:
                        return "unknown setting";
                    case UserSettingSetResult::Disabled:
                        return "disabled";
                    case UserSettingSetResult::Conflict:
                        return "key conflict";
                }
                return nullptr;
            }

            /** @brief 설정 @p def 의 한 줄을 @p outRow 에 채웁니다. 줄은 프레임마다 다시 쓰므로 종류에 없는 칸도 비운다. */
            static void fillRow( const UserSettingsSubsystem& userSettings, const UserSettingDef& def, vector<UserSettingOption>& listOption, UserSettingsRow& outRow )
            {
                outRow._id          = def._id;
                outRow._label       = resolveText( def._textKey, def._id );
                outRow._description = def._descriptionKey.empty() ? "" : LocalizedText::find( def._descriptionKey, "" ); // 문구가 없으면 키 대신 id 툴팁
                outRow._value       = userSettings.getValue( def._id );
                outRow._kind        = def._type;
                outRow._minValue    = def._minValue;
                outRow._maxValue    = def._maxValue;
                outRow._bPending    = userSettings.isPending( def._id );
                outRow._bEnabled    = userSettings.isSettingEnabled( def._id );
                outRow._bTypedValue = false;
                outRow._valueLabel.clear();
                outRow._glyph.clear();
                // 아래 세 칸의 핸들은 스키마에서 꺼낸 정의로 풀어 언제나 풀린다. 못 풀면 `resolveKey` 가 오류를 남기고 View 는 칸을 그리지 않는다.
                switch ( def._type )
                {
                    case UserSettingKind::Bool:
                    {
                        const optional<UserSettingKey<bool>> key = userSettings.resolveKey<bool>( def._id );
                        outRow._bTypedValue                      = key.has_value();
                        if ( key.has_value() )
                            outRow._bBoolValue = userSettings.getBoolValue( *key );
                        break;
                    }
                    case UserSettingKind::Int:
                    {
                        const optional<UserSettingKey<int32>> key = userSettings.resolveKey<int32>( def._id );
                        outRow._bTypedValue                       = key.has_value();
                        if ( key.has_value() )
                            outRow._intValue = userSettings.getIntValue( *key );
                        break;
                    }
                    case UserSettingKind::Float:
                    {
                        const optional<UserSettingKey<float32>> key = userSettings.resolveKey<float32>( def._id );
                        outRow._bTypedValue                         = key.has_value();
                        if ( key.has_value() )
                            outRow._floatValue = userSettings.getFloatValue( *key );
                        break;
                    }
                    case UserSettingKind::Enum:
                    {
                        // 선택지도 스키마의 현지화 이름(`Borderless`)으로 보인다. 저장 · 비교는 값으로 한다.
                        userSettings.collectChoices( def._id, listOption );
                        outRow._valueLabel = outRow._value.empty() ? "(default)" : outRow._value.c_str();
                        for ( const UserSettingOption& option : listOption )
                        {
                            if ( option._value == outRow._value )
                                outRow._valueLabel = resolveText( option._textKey, option._value );
                        }
                        break;
                    }
                    case UserSettingKind::KeyBinding:
                    {
                        outRow._glyph = userSettings.getBindingGlyph( def._id, InputGlyphStyle::KeyboardMouse );
                        break;
                    }
                    case UserSettingKind::String:
                    case UserSettingKind::Count:
                    {
                        break;
                    }
                }
            }

            /** @brief 적용 · 되돌리기를 기다리는 보류 값이 있으면 1 입니다(감시 값 `Editor.UserSettingsPending`). 설정 매니저가 없으면(설정 없이 도는 테스트 · 종료 뒤) 값을 내지 않는다. */
            [[nodiscard]] static bool tryGetPending( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UserSettingsSubsystem* pUserSettings = editor::findSubsystem<UserSettingsSubsystem>();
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
    SW_AUTOMATION_WATCH( editorUserSettingsPending, "Editor.UserSettingsPending", "1 while user settings hold pending values that Apply or Revert has not settled",
                         &UserSettingsViewModelInternal::tryGetPending, Simulation );

    UserSettingsViewModel::UserSettingsViewModel()
        : _status{}
        , _listDef{}
        , _listOption{}
    {
    }

    void UserSettingsViewModel::gather( UserSettingsViewState& outState )
    {
        const UserSettingsSubsystem&          userSettings = getUserSettings();
        const vector<UserSettingCategoryDef>& listCategory = userSettings.getCategories();
        outState._listCategory.resize( listCategory.size() ); // 줄 · 글의 저장 공간을 프레임마다 다시 쓴다
        for ( uint32 categoryIndex = 0; categoryIndex < static_cast<uint32>( listCategory.size() ); ++categoryIndex )
        {
            const UserSettingCategoryDef& category = listCategory[categoryIndex];
            UserSettingsCategoryRow&      row      = outState._listCategory[categoryIndex];
            row._id                                = category._id;
            row._label                             = getCategoryLabel( category );
            userSettings.collectSettings( category._id, _listDef );
            row._listRow.resize( _listDef.size() );
            for ( uint32 rowIndex = 0; rowIndex < static_cast<uint32>( _listDef.size() ); ++rowIndex )
            {
                UserSettingsViewModelInternal::fillRow( userSettings, *_listDef[rowIndex], _listOption, row._listRow[rowIndex] );
            }
        }
        outState._status             = _status;
        outState._confirmSecondsLeft = userSettings.getConfirmSecondsLeft();
        outState._bPending           = userSettings.hasPendingChanges();
        outState._bRestartRequired   = userSettings.isRestartRequired();
        outState._bAwaitingConfirm   = userSettings.isAwaitingConfirm();
    }

    void UserSettingsViewModel::collectChoices( const hashed_string& id, vector<UserSettingsChoiceRow>& outListChoice )
    {
        getUserSettings().collectChoices( id, _listOption );
        outListChoice.resize( _listOption.size() );
        for ( uint32 optionIndex = 0; optionIndex < static_cast<uint32>( _listOption.size() ); ++optionIndex )
        {
            const UserSettingOption& option   = _listOption[optionIndex];
            outListChoice[optionIndex]._value = option._value;
            outListChoice[optionIndex]._label = UserSettingsViewModelInternal::resolveText( option._textKey, option._value );
        }
    }

    void UserSettingsViewModel::setPendingBool( const hashed_string& id, bool bValue )
    {
        reportSetResult( id, getUserSettings().setPendingBoolValue( id, bValue ) );
    }

    void UserSettingsViewModel::setPendingInt( const hashed_string& id, int32 value )
    {
        reportSetResult( id, getUserSettings().setPendingIntValue( id, value ) );
    }

    void UserSettingsViewModel::setPendingFloat( const hashed_string& id, float32 value )
    {
        reportSetResult( id, getUserSettings().setPendingFloatValue( id, value ) );
    }

    void UserSettingsViewModel::setPendingText( const hashed_string& id, string_view value )
    {
        reportSetResult( id, getUserSettings().setPendingValue( id, value ) );
    }

    void UserSettingsViewModel::setPendingBinding( const hashed_string& id, string_view slotText )
    {
        reportSetResult( id, getUserSettings().setPendingBinding( id, slotText, UserSettingBindingPolicy::Swap ) );
    }

    void UserSettingsViewModel::applyPending()
    {
        // 저장 실패 · 거절된 설정 이름은 매니저가 경고로 남긴다. 창은 몇 개인지만 보인다.
        const UserSettingsApplyResult result = getUserSettings().applyPending();
        _status.clear();
        if ( result._failedCount > 0 )
        {
            fixed_string<constant::buffer::kMax64> text;
            formatstring( text, "%# setting(s) rejected - see the log", result._failedCount );
            _status = text.c_str();
        }
    }

    void UserSettingsViewModel::revertPending()
    {
        getUserSettings().revertPending();
        _status.clear(); // 거절 줄은 지난 Apply 의 것이다. 되돌린 뒤에 남기면 지금 값이 거절된 것처럼 보인다
    }

    void UserSettingsViewModel::resetCategory( const hashed_string& categoryID )
    {
        getUserSettings().resetCategoryToDefaults( categoryID );
        _status.clear();
    }

    void UserSettingsViewModel::confirmDisplayChange()
    {
        getUserSettings().confirmChanges();
    }

    void UserSettingsViewModel::revertDisplayChangeNow()
    {
        getUserSettings().revertChangesNow();
    }

    const utf8* UserSettingsViewModel::getCategoryLabel( const UserSettingCategoryDef& category )
    {
        return UserSettingsViewModelInternal::resolveText( category._textKey, category._id );
    }

    UserSettingsSubsystem& UserSettingsViewModel::getUserSettings()
    {
        return editor::getSubsystem<UserSettingsSubsystem>();
    }

    void UserSettingsViewModel::reportSetResult( const hashed_string& id, UserSettingSetResult result )
    {
        // 글 칸은 글자마다 보류를 넣어 쓰는 도중의 키 글(`Key.Sp`)도 거절된다. 로그 대신 덮어쓰는 상태 줄 하나로 알린다.
        const utf8* pReason = UserSettingsViewModelInternal::findFailureReason( result );
        if ( pReason == nullptr )
        {
            _status.clear();
            return;
        }
        fixed_string<constant::buffer::kMax256> text;
        formatTruncated( text, "'%#' was not changed: %#", id.c_str(), pReason );
        _status = text.c_str();
    }
} // namespace sw::editor
