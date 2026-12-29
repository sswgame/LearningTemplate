/**
 * @file CommanderComponent.h
 * @brief 지휘관입니다(배틀필드 커맨더 모드). 분대에 이동 명령을 내리고, 재사용 대기시간이 있는 지원(포격 · 드론)을 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CommanderComponent
     * @brief 한 편의 지휘관입니다. 명령은 게임 스레드의 `Exec` 호출로 받습니다.
     */
    REFLECT( Category = "Match", DisplayName = "Commander", Tooltip = "Orders one team's squads and calls support with a cooldown" )
    class SW_GAME_API CommanderComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CommanderComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit CommanderComponent( GameObject& owner );
        ~CommanderComponent() override = default;

        void onTick( TickContext& context ) override;

        int32   getTeam() const { return _team; }
        float32 getSupportWait() const { return _supportWait.getRemaining(); }

        /** @brief 분대 @p squad 의 병사를 @p targetName 오브젝트 자리로 보냅니다. 명령받은 병사가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Match", DevCommand )
        bool orderSquad( int32 squad, const string& targetName );
        /** @brief @p targetName 오브젝트 자리에 지원을 부릅니다. 대기시간이거나 대상이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Match", DevCommand )
        bool callSupport( const string& targetName );

    private:
        void stepOnce();

    private:
        PROPERTY( Category = "Commander", DisplayName = "Team", Min = 0 )
        int32 _team{ 0 };
        PROPERTY( Category = "Commander", DisplayName = "Support Prefab", Required )
        AssetRef<PrefabAsset> _supportPrefab{};
        PROPERTY( Category = "Commander", DisplayName = "Support Cooldown", Min = 0.0, Units = s )
        Duration _supportCooldown{ Duration::fromSeconds( 30 ) };

        PROPERTY( RuntimeState )
        Countdown _supportWait{};
        PROPERTY( RuntimeState, Watch = "Commander.Supports", Tooltip = "Support calls made" )
        int32 _supportCount{ 0 };
    };
} // namespace sw
