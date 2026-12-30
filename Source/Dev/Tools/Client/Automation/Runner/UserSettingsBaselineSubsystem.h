/**
 * @file UserSettingsBaselineSubsystem.h
 * @brief 무인 실행이 기동할 때의 사용자 설정 확정 값을 기억하고, 시나리오 체인의 다음 단계 앞에서 그 값으로 되돌립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

namespace sw
{
    class CommandLine;
    class UserSettingsSubsystem;

    struct UserSettingEvent;

    /**
     * @class UserSettingsBaselineSubsystem
     * @brief 자동화 단계 경계의 기준 확정 값입니다. 엔진 기동의 적용이 끝났다는 통보(`UserSettingEventType::StartupApplied`)에서 뜨고, 자동화 세션이 `restore` 로 되돌린다.
     * @details 시나리오 체인은 단계마다 새 프로세스처럼 시작해야 한다. 세션은 전역 변수만 되돌리므로 핸들러 대상(언어 · 키 바인딩 · 화질 묶음)과 확정 값은 이 기준이 되돌린다.
     *          엔진이 선 뒤에 만들어지는 자동화 세션은 기동 값을 볼 수 없어, 설정이 초기화되기 전에 만들어지는 기동 단계가 든다.
     */
    class SW_DEV_TOOLS_API UserSettingsBaselineSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "UserSettingsBaselineSubsystem", MemoryTag::EngineMisc );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient; ///< 사용자 설정이 서는 호스트와 같다

        /** @param userSettings · commandLine 이것보다 먼저 만들어지고 나중에 사라진다(공장이 받는다). */
        UserSettingsBaselineSubsystem( UserSettingsSubsystem& userSettings, const CommandLine& commandLine );

        /**
         * @brief 기준과 다른 확정 값(보류 · 확인 대기 포함)을 기준으로 되돌려 대상에 다시 넣습니다. 사용자 파일에는 쓰지 않습니다. 기준이 없으면(사람이 켠 실행) 아무 일도 하지 않습니다.
         * @details 전역 변수 대상은 기동 적용처럼 넣는다 — 명령줄로 준 변수(`<Launch>`)를 덮지 않는다. 다음 실행에 닿는 설정(`NeedsRestart`)은 확정 값만 되돌린다.
         * @return 되돌린 설정 수입니다.
         */
        uint32 restore();

    private:
        void onSettingEvent( const UserSettingEvent& event );

    private:
        UserSettingsSubsystem&         _userSettings;
        const CommandLine&             _commandLine;
        vector<ScalabilityPresetValue> _listValue; ///< 기준 확정 값. 설정 id 로 찾아 기준 뒤에 스키마가 늘어도 어긋나지 않는다
        Subscription                   _settingSubscription;

        SW_SUBSYSTEM_SLOT( UserSettingsBaselineSubsystem, Required, ScopeOnly );
    };
} // namespace sw
