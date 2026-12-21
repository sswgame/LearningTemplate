/**
 * @file MonsterHuntCombat.h
 * @brief 위쳐 전투를 다룹니다. 빠른 공격, 강한 공격, 회피, 구르기의 스태미나(기반 `RegenGauge`), 표식(기력 소모, 표식 위력 능력치, 기반 `SkillTreeState` 로 대체 시전 해금,
 *        기반 `ElementChart` 상태이상), 아드레날린 포인트(적중으로 쌓이고 피격으로 줄어듦)를 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ElementChart;
    class SkillTreeState;
    class StatBlock;
    class MonsterHuntCatalog;

    /** @brief 스태미나를 쓰는 몸 동작입니다. */
    enum class MonsterHuntAction : uint8
    {
        FastAttack = 0,
        StrongAttack,
        Dodge,
        Roll
    };

    /** @brief 동작과 표식의 결과입니다. */
    ENUM()
    enum class MonsterHuntCombatResult : uint8
    {
        Ok = 0,
        UnknownSign,
        NotEnoughStamina,
        AlternateLocked ///< 대체 시전 스킬을 배우지 않았다
    };

    /** @brief 표식 한 번의 결과입니다. */
    struct MonsterHuntSignCast
    {
        hashed_string           _signID{};
        hashed_string           _element{};
        hashed_string           _status{}; ///< 걸린 상태이상(없으면 빈 이름)
        float32                 _power{ 0.0f };
        uint8                   _bAlternate{ SW_FALSE };
        MonsterHuntCombatResult _result{ MonsterHuntCombatResult::Ok };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MonsterHuntCombat
     * @brief 위쳐 한 명의 전투 자원입니다. 표식과 몸 동작이 같은 스태미나(기력)를 씁니다. 표식 위력 = 기본 위력 × (1 + 위력 능력치 / 100)
     *        (× 대체 시전 배율)입니다. 아드레날린은 실수로 쌓이고 정수 부분이 포인트이며, 포인트 하나마다 피해 배율이 오릅니다. 시드가 같으면 같은 상태이상이 걸립니다.
     */
    REFLECT( Abstract )
    class SW_KIT_API MonsterHuntCombat
    {
    public:
        REFLECT_BODY();

        /** @brief 카탈로그의 전투 수치로 만듭니다(카탈로그를 빌립니다). 스태미나 설정이 범위 밖이면 오류를 남기고 빈 값을 반환합니다. */
        [[nodiscard]] static optional<MonsterHuntCombat> make( const MonsterHuntCatalog& catalog, uint32 seed );
        void                                             update( GameSeconds frameTime ) { _stamina.update( frameTime ); }
        /** @brief 몸 동작을 합니다. 스태미나가 모자라면 하지 않습니다(빠른 공격은 보통 공짜입니다). */
        MonsterHuntCombatResult spendActionCost( MonsterHuntAction action );
        /**
         * @brief 표식을 겁니다.
         * @param pSkill 대체 시전 해금을 확인할 스킬 트리(없으면 대체 시전 불가) @param stats 위력 능력치를 읽는 곳 @param pChart 상태이상을 굴릴 상성 테이블(없으면 굴리지 않음)
         */
        MonsterHuntSignCast castSign( const hashed_string& signID, bool bAlternate, const SkillTreeState* pSkill, const StatBlock& stats, const ElementChart* pChart );
        /** @brief 공격이 맞았음을 알립니다. 아드레날린이 쌓입니다. */
        void registerHitLanded();
        /** @brief 맞았음을 알립니다. 아드레날린이 줄어듭니다. */
        void registerHitTaken();
        /** @brief 아드레날린 포인트를 모두 씁니다(아드레날린 기술). 쓴 포인트를 반환합니다. */
        int32 consumeAdrenalinePoints();

        /** @brief 아드레날린 포인트에 따른 피해 배율을 반환합니다. */
        float32           computeDamageScale() const;
        float32           getAdrenaline() const { return _adrenaline; }
        int32             getAdrenalinePoints() const;
        float32           getActionCost( MonsterHuntAction action ) const;
        const RegenGauge& getStamina() const { return _stamina; }
        RegenGauge&       getStamina() { return _stamina; }
        /**
         * @brief 스태미나 게이지, 난수, 아드레날린을 씁니다. 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        MonsterHuntCombat( const MonsterHuntCatalog& catalog, const RegenGauge& stamina, uint32 seed );

    private:
        const MonsterHuntCatalog* _pCatalog;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _adrenaline{ 0.0f };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        RegenGauge _stamina{};
    };
} // namespace sw
