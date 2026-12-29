/**
 * @file AdventureVitals.h
 * @brief 젤다의 몸 상태입니다. 하트(4분의 1 단위), 하트 조각(모으면 그릇 하나), 하트 그릇, 마법 게이지(두 배 마법), 스태미나 그릇을 다룹니다.
 *        오르기, 질주, 활공, 수영은 스태미나를 쓰고, 스태미나가 바닥나면 각각 떨어지거나 멈추거나 물에 빠집니다.
 * @details 하트는 기반 `HealthStateMachine`(체력 = 하트 × 4)가, 마법과 스태미나는 욕구 수치(`NeedSet`)가 맡는다. 스태미나를 0까지 쓰면 탈진 상태가 되어 `_staminaRecoverLevel` 까지 다시 찰 때까지 어떤 행동도 스태미나를 쓰지 못한다(야생의 숨결의 붉은 바퀴).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 몸의 수치입니다. 하트는 개수로, 피해와 회복은 4분의 1 하트 단위로 셉니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `AdventureVitals::initialize` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API AdventureVitalsRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 1 )
        int32 _maxHeartCount{ 20 }; ///< _startHeartCount 의 범위 필드라 그보다 먼저 둔다(고정 배치 코덱이 범위 값을 먼저 읽는다)
        PROPERTY( Min = 1, Max = "_maxHeartCount" )
        int32 _startHeartCount{ 3 };
        PROPERTY( Min = 1 )
        int32 _piecesPerHeart{ 4 }; ///< 하트 조각이 이만큼 모이면 하트 그릇 하나가 된다
        PROPERTY( Min = 1.0 )
        float32 _magicMax{ 48.0f };
        PROPERTY( Min = 0.0 )
        float32 _magicUpgrade{ 48.0f }; ///< 두 배 마법이 더하는 양
        PROPERTY( Min = 1.0 )
        float32 _staminaMax{ 100.0f }; ///< 처음 스태미나 바퀴 하나의 양
        PROPERTY( Min = 0.0 )
        float32 _staminaVessel{ 20.0f };
        PROPERTY( Min = 0.0 )
        float32 _staminaVesselMax{ 200.0f }; ///< 그릇으로 늘릴 수 있는 보너스의 최대값
        PROPERTY( Min = 0.0 )
        float32 _staminaRegenRate{ 40.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _staminaRegenDelay{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 0.001, Max = "_staminaMax" )
        float32 _staminaRecoverLevel{ 100.0f }; ///< 탈진한 뒤 이만큼 다시 차야 스태미나를 쓸 수 있다
        PROPERTY( Min = 0.0 )
        float32 _climbDrain{ 10.0f }; ///< 초당 소모량
        PROPERTY( Min = 0.0 )
        float32 _sprintDrain{ 15.0f };
        PROPERTY( Min = 0.0 )
        float32 _glideDrain{ 6.0f };
        PROPERTY( Min = 0.0 )
        float32 _swimDrain{ 8.0f };
        PROPERTY( Min = 0 )
        int32 _drownDamage{ 4 }; ///< 수영 중 스태미나가 바닥나 빠졌을 때 받는 피해(4분의 1 하트)
    };

    class Archive;
    class ValidationContext;

    /** @brief 스태미나 한 틱의 결과입니다. 게임이 그 행동을 어떻게 끝낼지 알려 줍니다. */
    ENUM()
    enum class AdventureStaminaResult : uint8
    {
        Continue = 0,
        Stop,  ///< 질주가 걷기로 바뀐다
        Fall,  ///< 오르기나 활공 중 바닥나서 떨어진다
        Drown, ///< 수영 중 바닥나서 피해를 입고 물가로 돌아간다(게임이 옮긴다)
    };

    /** @brief 행동 하나가 쓰는 스태미나와, 다 썼을 때의 결과입니다. 소모 칸이 nullptr 이면 쓰지 않고 다시 찹니다. */
    struct AdventureStaminaRow
    {
        float32 AdventureVitalsRules::* _pDrain;
        AdventureStaminaResult          _exhausted;
    };

    /** @brief 스태미나를 쓰는 행동마다의 줄입니다. 행동을 더하면 멤버 한 줄을 둔다. */
    struct AdventureStaminaActions
    {
        AdventureStaminaRow _idle{ nullptr, AdventureStaminaResult::Continue }; ///< 아무것도 쓰지 않는다. 스태미나가 다시 찬다
        AdventureStaminaRow _climb{ &AdventureVitalsRules::_climbDrain, AdventureStaminaResult::Fall };
        AdventureStaminaRow _sprint{ &AdventureVitalsRules::_sprintDrain, AdventureStaminaResult::Stop };
        AdventureStaminaRow _glide{ &AdventureVitalsRules::_glideDrain, AdventureStaminaResult::Fall };
        AdventureStaminaRow _swim{ &AdventureVitalsRules::_swimDrain, AdventureStaminaResult::Drown };
    };

    /** @brief 지금 스태미나를 쓰는 행동입니다(`&AdventureStaminaActions::_climb`). */
    using AdventureStaminaAction = const AdventureStaminaRow AdventureStaminaActions::*;

    /**
     * @class AdventureVitals
     * @brief 플레이어 한 명의 하트, 마법, 스태미나입니다. 시간은 `updateStamina` 로만 흐릅니다(결정적).
     * @details 하트 그릇이 늘면 하트가 가득 찬다(젤다의 그릇 획득). 그 밖의 회복은 `heal` 로 한다.
     *          상태는 리플렉션 상태 칸(하트 수 · 조각 · 두 배 마법 · 체력 · 마력 · 지구력)이다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_KIT_API AdventureVitals
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kQuartersPerHeart = 4;

        /** @brief 기본 설정(`AdventureVitalsRules{}`, 범위 안)으로 시작합니다. 다른 설정은 `initialize` 로 줍니다. */
        AdventureVitals();

        /** @brief 설정을 받고 처음 상태로 시작합니다. 범위 밖(`AdventureVitalsRules` 의 `PROPERTY( Min · Max )`)이면 오류를 남기고 false 를 반환하며 상태는 그대로입니다. */
        [[nodiscard]] bool initialize( const AdventureVitalsRules& settings );

        /** @brief 4분의 1 하트 단위로 피해를 줍니다. 이번에 죽었으면 true 를 반환합니다. */
        [[nodiscard]] bool applyDamage( int32 quarters );
        /** @brief 4분의 1 하트 단위로 회복하고, 실제로 찬 양을 반환합니다. */
        int32 heal( int32 quarters );
        /** @brief 하트 조각 하나를 얻습니다. 이번에 그릇 하나가 완성되었으면 true 를 반환합니다. 이미 최대면 조각이 쌓이지 않으므로 false 입니다. */
        bool addHeartPiece();
        /** @brief 하트 그릇 하나를 얻고 체력을 가득 채웁니다. 이미 최대면 false 를 반환합니다. */
        bool addHeartContainer();
        /** @brief 쓰러진 뒤(또는 쉬는 자리에서) 체력을 가득 채워 다시 섭니다. 하트 수 · 조각 · 마법 · 스태미나는 그대로입니다. 죽은 체력은 `heal` 이 채우지 않는다. */
        [[nodiscard]] bool revive();

        /** @brief 두 배 마법을 받습니다. 이미 받았으면 false 를 반환합니다. */
        bool upgradeMagic();

        /** @brief 이번 틱의 스태미나 행동을 처리합니다. 스태미나가 바닥나면 행동마다 정해진 결과를 반환하며, 수영이면 피해까지 줍니다. */
        AdventureStaminaResult updateStamina( AdventureStaminaAction action, GameSeconds frameTime );
        /** @brief 스태미나 그릇 하나를 얻습니다. 이미 최대면 false 를 반환합니다. */
        bool addStaminaVessel();

        /** @brief 쌓인 체력 알림(맞음, 찬 양, 죽음)을 @p outListEvent 뒤에 붙이고 비웁니다. 부르지 않으면 알림이 끝없이 쌓입니다. */
        void pollHealthEvents( vector<HealthEvent>& outListEvent ) { _health.pollEvents( outListEvent ); }

        float32 getStamina() const;
        float32 getStaminaMax() const;
        /** @brief 지구력을 다 써 다시 찰 때까지 어떤 행동도 못 하면 true 입니다. */
        bool isStaminaExhausted() const;
        /** @brief 쓰러져 `revive` 를 기다리면 true 입니다. */
        bool isDowned() const { return computeHealthQuarters() <= 0; }

        int32 getHeartCount() const { return _heartCount; }
        /** @brief 남은 체력(4분의 1 하트 단위)입니다. */
        int32 computeHealthQuarters() const;

        /**
         * @brief 하트 수, 조각 수, 두 배 마법, 체력(`HealthStateMachine`), 마력과 지구력(`NeedSet`)을 씁니다. 설정은 `initialize` 에서 받은 것이라 싣지 않습니다. 체력 최대값은 하트 수로 다시 계산합니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 하트 수가 설정 범위 밖이거나, 체력 · 마력 · 지구력이 그 최대를 넘거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_REFLECTED_STATE_IO()
        /** @brief 읽기 검사입니다(하트 수 · 조각은 설정 안, 체력 · 마력 · 지구력은 최대 이하, 보너스는 받은 만큼). 몸을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;
        /**
         * @brief 상태를 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)가 부릅니다. 체력 최대값을 읽은 하트 수로 다시 세운다(체력 값은 그대로).
         * @details 하트 수가 설정 밖이거나 체력이 새 최대를 넘으면 설정을 두고, 읽기 검사가 거절한다(처리기는 읽기 검사보다 먼저 돈다).
         */
        void finishStateRead();

    private:
        friend struct AdventureVitalsTestAccess; ///< 테스트만 비공개 멤버를 본다

        int32 getMaxHealthQuarters() const { return _heartCount * kQuartersPerHeart; }

    private:
        PROPERTY( NoSave )
        AdventureVitalsRules _settings; ///< 규칙이다. `initialize` 가 넣고 상태 바이트에는 싣지 않는다(읽기 검사가 이 값을 본다)
        PROPERTY( RuntimeState, Min = 1 )
        int32 _heartCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _heartPieceCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bMagicUpgraded{ SW_FALSE };
        PROPERTY( RuntimeState )
        HealthStateMachine _health{}; ///< 최대값은 읽은 하트 수로 읽은 뒤 처리가 다시 세운다(`finishStateRead`)
        PROPERTY( NoSave )
        NeedCatalog _needCatalog; ///< 설정에서 만든 마력 · 지구력 표다(`initialize`)
        PROPERTY( RuntimeState )
        NeedSet _needs{};
    };
} // namespace sw
