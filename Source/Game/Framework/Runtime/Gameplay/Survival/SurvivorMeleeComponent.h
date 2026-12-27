/**
 * @file SurvivorMeleeComponent.h
 * @brief 생존자의 근접 공격입니다. 폰 버튼으로 손이 닿는 가장 가까운 감염체를 때리거나 다리를 걷어찹니다(Project Zomboid 의 무기 휘두르기 · 밀치기).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 근접 공격이 읽는 특전(`CharacterGrowthComponent` 의 스킬 `<Stats>`) 이름입니다. */
    struct SurvivorMeleeStat
    {
        static constexpr utf8 kStrikeDamage[] = "meleeDamage";
        static constexpr utf8 kKickDamage[]   = "kickDamage";

        static constexpr const utf8* kArrName[] = { kStrikeDamage, kKickDamage };
    };

    /**
     * @class SurvivorMeleeComponent
     * @brief `_strikeButton` 은 몸통을, `_kickButton` 은 다리를 때립니다. 다리가 부서진 감염체는 기어 옵니다(`InfectedComponent`).
     *        같은 오브젝트에 `CharacterGrowthComponent` 가 있으면 쓰러뜨릴 때 경험치를 주고, 특전 수치(`SurvivorMeleeStat`)를 더합니다. 그 밖의 이름을 적은 특전은 시작할 때 오류입니다.
     * @details 대상은 감염체 컴포넌트 목록에서 거리로 고릅니다(감염체에 충돌체를 달면 뒤쪽의 시선을 앞쪽이 막는다). 벽 · 문 너머는 때리지 않습니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Survivor Melee", Tooltip = "Pawn buttons that hit or kick the nearest threat in reach" )
    class SW_GAME_API SurvivorMeleeComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit SurvivorMeleeComponent( GameObject& owner );
        ~SurvivorMeleeComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /**
         * @brief 손이 닿는 가장 가까운 감염체를 한 번 때립니다(게임 스레드, 틱 밖). @p bKick 이면 다리를 걷어찹니다.
         * @return 때릴 대상이 없거나 다음 공격까지의 시간이 남았으면 false 입니다.
         */
        bool strike( GameObjectManager& manager, bool bKick );
        /** @brief 지금 때리면 맞을 감염체가 있으면 true 입니다. */
        FUNCTION( Watch = "Survival.CanStrike", Tooltip = "1 while a threat is in reach and the cooldown has passed" )
        bool  canStrike() const;
        int32 getKillCount() const { return _killCount; }

    private:
        PROPERTY( Category = "Melee", DisplayName = "Strike Button", Tooltip = "Pawn intent button that hits the body" )
        hashed_string _strikeButton{};
        PROPERTY( Category = "Melee", DisplayName = "Kick Button", Tooltip = "Pawn intent button that kicks the legs" )
        hashed_string _kickButton{};
        PROPERTY( Category = "Melee", DisplayName = "Reach", Min = 0.0, Units = m )
        float32 _reach{ 1.8f };
        PROPERTY( Category = "Melee", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 50.0f };
        PROPERTY( Category = "Melee", DisplayName = "Leg Damage", Min = 0.0 )
        float32 _legDamage{ 40.0f };
        PROPERTY( Category = "Melee", DisplayName = "Cooldown", Min = 0.0, Units = s )
        Duration _cooldown{ Duration::fromMilliseconds( 400 ) };

        PROPERTY( Category = "Melee", DisplayName = "Kill Experience", Min = 0, Tooltip = "Character experience for each threat put down" )
        int32 _killExperience{ 100 };

        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _cooldownLeft{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Watch = "Survival.Kills", Tooltip = "Threats this survivor has put down" )
        int32 _killCount{ 0 };

        PROPERTY( Transient )
        optional<int32> _strikeIndex;
        PROPERTY( Transient )
        optional<int32> _kickIndex;
    };
} // namespace sw
