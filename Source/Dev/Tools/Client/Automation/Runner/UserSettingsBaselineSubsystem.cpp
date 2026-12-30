#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/UserSettingsBaselineSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/CommandLine/CommandLine.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 고치는 사용자 설정의 비공개 멤버입니다(`PrivateField`). 공개 길(`applyValue`)은 파일에 쓰고 품질 번들을 거절해 되돌리기에 쓸 수 없다. */
        template <typename TName>
        constexpr UnboundPrivateField kUserSettingsBaselineField{};
        template <>
        constexpr PrivateField<&UserSettingsSubsystem::_schema> kUserSettingsBaselineField<struct BaselineSchema>{};
        template <>
        constexpr PrivateField<&UserSettingsSubsystem::_valueTable> kUserSettingsBaselineField<struct BaselineValueTable>{};
        template <>
        constexpr PrivateField<&UserSettingsSubsystem::_confirm> kUserSettingsBaselineField<struct BaselineConfirm>{};
        template <>
        constexpr PrivateField<&UserSettingsSubsystem::_onEvent> kUserSettingsBaselineField<struct BaselineEvent>{};
    } // namespace

    UserSettingsBaselineSubsystem::UserSettingsBaselineSubsystem( UserSettingsSubsystem& userSettings, const CommandLine& commandLine )
        : _userSettings{ userSettings }
        , _commandLine{ commandLine }
        , _listValue{}
        , _settingSubscription{ userSettings.registerEventListener( SW_DELEGATE_METHOD( UserSettingEventListener, &UserSettingsBaselineSubsystem::onSettingEvent, this ) ) }
    {
    }

    void UserSettingsBaselineSubsystem::onSettingEvent( const UserSettingEvent& event )
    {
        if ( event._type != UserSettingEventType::StartupApplied || _commandLine.isAutomatedRun() == false )
            return;
        const vector<UserSettingDef>&            listSetting = kUserSettingsBaselineField<BaselineSchema>.read( _userSettings ).getSettings();
        const UserSettingsSubsystem::ValueTable& valueTable  = kUserSettingsBaselineField<BaselineValueTable>.read( _userSettings );
        _listValue.clear();
        _listValue.reserve( valueTable.getCount() );
        for ( uint32 settingIndex = 0; settingIndex < valueTable.getCount(); ++settingIndex )
        {
            _listValue.push_back( ScalabilityPresetValue{ listSetting[settingIndex]._id, valueTable.getCommitted( settingIndex ) } );
        }
    }

    uint32 UserSettingsBaselineSubsystem::restore()
    {
        if ( _listValue.empty() )
            return 0;
        const UserSettingsSchema&          schema        = kUserSettingsBaselineField<BaselineSchema>.read( _userSettings );
        UserSettingsSubsystem::ValueTable& valueTable    = kUserSettingsBaselineField<BaselineValueTable>.edit( _userSettings );
        const auto                         listHeld      = kUserSettingsBaselineField<BaselineConfirm>.edit( _userSettings ).release();
        uint32                             restoredCount = 0;
        for ( const ScalabilityPresetValue& baseline : _listValue )
        {
            const optional<uint32> settingFound = schema.findSettingIndex( baseline._settingID );
            if ( settingFound.has_value() == false )
                continue;
            const uint32 settingIndex = *settingFound;
            const bool   bUnconfirmed = ContainerUtil::containsIf( listHeld, [settingIndex]( const auto& held )
            { return held._settingIndex == settingIndex; } );
            const bool   bInTarget    = valueTable.discardPending( settingIndex ) || bUnconfirmed; // 보류한 `Immediate` 값은 이미 대상에 들어가 있다
            if ( valueTable.getCommitted( settingIndex ) == baseline._value && bInTarget == false )
                continue;
            valueTable.setCommitted( settingIndex, baseline._value );
            const UserSettingDef& def = schema.getSettings()[settingIndex];
            if ( def._applyTiming != UserSettingApplyTiming::NeedsRestart )
            {
                const bool bStartup = def._targetType == UserSettingTargetType::GlobalVariable;
                (void)ReflectedMethod<bool( uint32, const string&, bool )>::call( _userSettings, "applyToTarget", settingIndex, baseline._value, bStartup ); // 대상이 없는 설정은 건너뛴다
            }
            kUserSettingsBaselineField<BaselineEvent>.edit( _userSettings ).broadcast( UserSettingEvent{ def._id, UserSettingEventType::Applied } );
            ++restoredCount;
        }
        return restoredCount;
    }

    // 사용자 설정을 받아 만들므로 설정이 초기화(기동 적용)되기 전에 통보를 건다.
    SW_ENGINE_SUBSYSTEM( UserSettingsBaselineSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<UserSettingsBaselineSubsystem>( scope.get<UserSettingsSubsystem>(), scope.get<CommandLine>() );
    } );
} // namespace sw
