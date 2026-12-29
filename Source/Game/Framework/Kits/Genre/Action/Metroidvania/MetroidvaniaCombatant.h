/**
 * @file MetroidvaniaCombatant.h
 * @brief 2D 소울라이크의 맞붙기를 다룹니다. 스태미나(기반 `RegenGauge`, 가드 게이지), 방어 판정(공용 `DefenseState` — 패리 · 가드 · 가드 붕괴),
 *        강인도(기반 `HealthStateMachine` 의 poise이며 깎이면 비틀거리고 그 상대에게는 반격 배율)를 관리합니다.
 * @details 시간은 `update` 로만 흐른다(결정적이다). 패리 판정의 목표 시각은 "공격이 닿는 순간", 곧 `receiveAttack` 을 호출한 시각이고, 누른 시각은 `pressGuard` 를
 *          호출한 시각이다. 너무 일찍 누르면(창 밖) 패리가 아니라 그냥 맞는다. 플레이어와 적이 같은 입구(`pressGuard` · `setGuarding`)를 쓴다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class MetroidvaniaCatalog;

    /**
     * @class MetroidvaniaCombatant
     * @brief 한 전투원의 체력, 스태미나, 방어 상태입니다. 적 하나도 같은 것을 씁니다(보스의 강인도가 붕괴하면 반격할 수 있습니다).
     * @details `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다).
     */
    REFLECT( Abstract )
    class SW_KIT_API MetroidvaniaCombatant
    {
    public:
        /** @brief `receiveAttack` 한 번의 결과입니다. */
        struct HitResult
        {
            DefenseResult _defense{};              ///< 방어 판정(결과 · 창 등급)
            float32       _healthDamage{ 0.0f };   ///< 실제로 깎인 체력
            uint8         _bStaggered{ SW_FALSE }; ///< 이번에 강인도가 무너졌다
        };

        REFLECT_BODY();

        /**
         * @brief 카탈로그의 체력, 스태미나, 패리 규칙으로 가득 찬 상태의 전투원을 만듭니다.
         * @details 체력 · 스태미나 규칙이 범위 밖이면 오류를 남기고 빈 값을 돌려줍니다(카탈로그를 읽을 때 이미 거절하므로 읽은 카탈로그는 닿지 않는다).
         *          기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 전투원이 형식으로 없으므로 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        [[nodiscard]] static optional<MetroidvaniaCombatant> make( const MetroidvaniaCatalog& catalog );
        /** @brief 시간을 흘립니다. 체력(강인도 회복), 스태미나, 반격 창이 갱신됩니다. */
        void update( GameSeconds frameTime );

        /** @brief 공격합니다. 스태미나가 모자라면 false 를 반환합니다(공격하지 못합니다). */
        [[nodiscard]] bool tryAttack();
        /** @brief 강공합니다. 비용만 다르고 조건은 `tryAttack` 과 같습니다. */
        [[nodiscard]] bool tryHeavyAttack();
        /** @brief 구르기와 회피를 합니다. 스태미나가 모자라면 false 를 반환합니다. */
        [[nodiscard]] bool tryDodge();
        /** @brief 지금 `tryDodge` 가 성공할지입니다. 회피가 몸의 대시로 일어나는 게임은 이것으로 누름을 거르고, 대시가 실제로 난 뒤에 `tryDodge` 로 씁니다. */
        bool canDodge() const;
        /** @brief 가드 버튼을 누릅니다(패리 창이 여기서 시작합니다). */
        void pressGuard();
        void setGuarding( bool bGuarding ) { _defense.setStance( bGuarding ? DefenseStance::Standing : DefenseStance::None ); }
        /** @brief 장비 · 성장이 창 · 게이지 비용을 바꾸는 입구(`DefenseState::setModifiers`)입니다. */
        DefenseState&       getDefense() { return _defense; }
        const DefenseState& getDefense() const { return _defense; }
        /** @brief 받는 피해 배율입니다(부적 넘겨 끼기, 난이도). */
        void setDamageTakenScale( float32 scale ) { _damageTakenScale = scale > 0.0f ? scale : 1.0f; }

        /**
         * @brief 공격이 지금 닿았음을 알립니다. 죽었거나 무적이면 `Ignored`, 아니면 공용 방어 판정(`DefenseState::resolve`)을 거쳐 피해를 넣습니다.
         * @param poiseDamage 강인도 피해
         * @param facingDot 바라보는 방향과 공격자 쪽의 내적(`DefenseState::Attack::_facingDot`)
         */
        HitResult receiveAttack( float32 damage, float32 poiseDamage, int32 attackerID = constant::invalid_index::kInt32, float32 facingDot = 1.0f );
        /**
         * @brief 내가 @p target 을 칠 때의 피해를 계산합니다. 패리 직후(반격 창)이거나 상대 강인도가 무너졌으면 반격 배율을 곱하고, 반격 창은 그 한 번으로 닫힙니다.
         */
        float32 applyRiposteMultiplier( float32 baseDamage, const MetroidvaniaCombatant& target );

        const HealthStateMachine& getHealthStateMachine() const { return _healthStateMachine; }
        HealthStateMachine&       getHealthStateMachine() { return _healthStateMachine; }
        const RegenGauge&         getStamina() const { return _stamina; }
        RegenGauge&               getStamina() { return _stamina; }

        /**
         * @brief 체력(`HealthStateMachine`), 지구력(`RegenGauge`), 받는 피해 배율, 방어 상태를 씁니다. 카탈로그 규칙은 만들 때 받은 것이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        MetroidvaniaCombatant( const MetroidvaniaCatalog& catalog, HealthStateMachine healthMachine, const RegenGauge& stamina );

    private:
        const MetroidvaniaCatalog* _pCatalog;
        PROPERTY( RuntimeState )
        HealthStateMachine _healthStateMachine{}; ///< 설정 상한 검사는 체력 기계의 `ReadValidate` 가 한다(`make` 가 `initialize` 한 사본에 읽는다)
        PROPERTY( RuntimeState )
        RegenGauge _stamina{};
        PROPERTY( RuntimeState )
        float32 _damageTakenScale{ 1.0f };
        PROPERTY( RuntimeState )
        DefenseState _defense{};
    };
} // namespace sw
