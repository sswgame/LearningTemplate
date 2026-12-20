/**
 * @file MetroidvaniaDuelist.h
 * @brief 2D 소울라이크의 맞붙기를 다룹니다. 스태미나(기반 `RegenGauge`), 패리(기반 `TimingJudge` 창이며 성공하면 반격 배율), 막기(스태미나로 받고 모자라면 가드 붕괴),
 *        강인도(기반 `HealthStateMachine` 의 poise이며 깎이면 비틀거리고 그 상대에게는 반격 배율)를 관리합니다.
 * @details 시간은 `update` 로만 흐른다(결정적이다). 패리 판정의 목표 시각은 "공격이 닿는 순간", 곧 `receiveAttack` 을 호출한 시각이고, 누른 시각은 `pressParry` 를
 *          호출한 시각이다. 너무 일찍 누르면(창 밖) 패리가 아니라 그냥 맞는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class MetroidvaniaCatalog;

    /** @brief 공격을 받은 결과의 갈래입니다(`MetroidvaniaDefenseResult::_result`). */
    ENUM()
    enum class MetroidvaniaDefenseKind : uint8
    {
        Hit = 0,     ///< 그냥 맞았다
        Blocked,     ///< 막았다(스태미나를 쓰고 체력은 조금 깎인다)
        GuardBroken, ///< 막았지만 스태미나가 모자라 가드가 깨졌다(그대로 맞는다)
        Parried,     ///< 패리에 성공했다(피해가 없고 반격 배율이 열린다)
        Ignored,     ///< 이미 죽었다
        Count
    };

    /** @brief `receiveAttack` 한 번의 결과입니다. */
    struct MetroidvaniaDefenseResult
    {
        hashed_string           _parryGrade{};         ///< 패리 창의 등급(Parried 일 때)
        float32                 _healthDamage{ 0.0f }; ///< 실제로 깎인 체력
        MetroidvaniaDefenseKind _result{ MetroidvaniaDefenseKind::Hit };
        uint8                   _bStaggered{ SW_FALSE }; ///< 이번에 강인도가 무너졌다
    };
} // namespace sw

namespace sw
{
    /**
     * @class MetroidvaniaDuelist
     * @brief 한 전투원의 체력, 스태미나, 패리, 막기입니다. 적 하나도 같은 것을 씁니다(보스의 강인도가 붕괴하면 반격할 수 있습니다).
     * @details `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다).
     */
    REFLECT( Abstract )
    class SW_KIT_API MetroidvaniaDuelist
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 카탈로그의 체력, 스태미나, 패리 규칙으로 가득 찬 상태의 전투원을 만듭니다.
         * @details 체력 · 스태미나 규칙이 범위 밖이면 오류를 남기고 빈 값을 돌려줍니다(카탈로그를 읽을 때 이미 거절하므로 읽은 카탈로그는 닿지 않는다).
         *          기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 전투원이 형식으로 없으므로 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        [[nodiscard]] static optional<MetroidvaniaDuelist> make( const MetroidvaniaCatalog& catalog );
        /** @brief 시간을 흘립니다. 체력(강인도 회복), 스태미나, 반격 창이 갱신됩니다. */
        void update( GameSeconds frameTime );

        /** @brief 공격합니다. 스태미나가 모자라면 false 를 반환합니다(공격하지 못합니다). */
        [[nodiscard]] bool tryAttack();
        /** @brief 구르기와 회피를 합니다. 스태미나가 모자라면 false 를 반환합니다. */
        [[nodiscard]] bool tryDodge();
        /** @brief 지금 `tryDodge` 가 성공할지입니다. 회피가 몸의 대시로 일어나는 게임은 이것으로 누름을 거르고, 대시가 실제로 난 뒤에 `tryDodge` 로 씁니다. */
        bool canDodge() const;
        /** @brief 패리 버튼을 누릅니다. 누른 시각을 기록해 두고 다음 공격 판정에서 한 번 씁니다. */
        void pressParry();
        void setGuarding( bool bGuarding ) { _bGuarding = bGuarding ? SW_TRUE : SW_FALSE; }
        /** @brief 받는 피해 배율입니다(부적 넘겨 끼기, 난이도). */
        void setDamageTakenScale( float32 scale ) { _damageTakenScale = scale > 0.0f ? scale : 1.0f; }

        /**
         * @brief 공격이 지금 닿았음을 알립니다. 패리 창, 막기, 맞기 순서로 판정합니다.
         * @param poiseDamage 강인도 피해(막으면 반만 들어가고 패리하면 없다)
         */
        MetroidvaniaDefenseResult receiveAttack( float32 damage, float32 poiseDamage, int32 attackerID = constant::invalid_index::kInt32 );
        /**
         * @brief 내가 @p target 을 칠 때의 피해를 계산합니다. 패리 직후(반격 창)이거나 상대 강인도가 무너졌으면 반격 배율을 곱하고, 반격 창은 그 한 번으로 닫힙니다.
         */
        float32 applyRiposteMultiplier( float32 baseDamage, const MetroidvaniaDuelist& target );

        bool                      isRiposteReady() const { return _riposteWindow.isActive(); }
        bool                      isGuarding() const { return _bGuarding == SW_TRUE; }
        const HealthStateMachine& getHealthMachine() const { return _healthMachine; }
        HealthStateMachine&       getHealthMachine() { return _healthMachine; }
        const RegenGauge&         getStamina() const { return _stamina; }
        RegenGauge&               getStamina() { return _stamina; }

        /**
         * @brief 체력(`HealthStateMachine`), 지구력(`RegenGauge`), 패리를 누른 뒤 지난 시간, 반격 창, 받는 피해 배율, 막기를 씁니다. 카탈로그 규칙은 만들 때 받은 것이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        MetroidvaniaDuelist( const MetroidvaniaCatalog& catalog, const HealthStateMachine& healthMachine, const RegenGauge& stamina );

    private:
        const MetroidvaniaCatalog* _pCatalog;
        PROPERTY( RuntimeState )
        HealthStateMachine _healthMachine{}; ///< 설정 상한 검사는 체력 기계의 `ReadValidate` 가 한다(`make` 가 `initialize` 한 사본에 읽는다)
        PROPERTY( RuntimeState )
        RegenGauge _stamina{};
        PROPERTY( RuntimeState )
        float32 _damageTakenScale{ 1.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bGuarding{ SW_FALSE };
        PROPERTY( RuntimeState )
        Countdown _riposteWindow{};
        /// 패리를 누른 뒤 지난 시간(초)입니다. 누르지 않았거나, 썼거나, 가장 넓은 창의 이른 폭을 넘겨 더는 어느 공격에도 닿지 않으면 비어 있다.
        /// 판 시각을 쌓지 않고 창 폭 안에서만 자라게 해서 긴 판에서도 float 해상도를 잃지 않는다.
        PROPERTY( RuntimeState, Min = 0 )
        optional<float32> _sinceParryPress{};
    };
} // namespace sw
