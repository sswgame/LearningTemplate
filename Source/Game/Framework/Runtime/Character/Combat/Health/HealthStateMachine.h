/**
 * @file HealthStateMachine.h
 * @brief 체력 상태 기계를 정의합니다.
 * @details 실드(먼저 깎인다), 체력, 재생, 기절(출혈과 부활), 죽음, 무적 시간, 경직 게이지를 다룬다.
 *          배틀로얄(실드, 기절, 동료 부활), 데드 바이 데이라이트(빈사, 치료, 갈고리 단계는 최대 기절 횟수), 캡슐파이터(다운치),
 *          소울라이크(강인도 붕괴), 리썰 컴퍼니, 위쳐, 젤다(체력과 재생)가 같은 상태 기계를 쓴다.
 *          엔진 컴포넌트가 아닌 보통 클래스라서 씬 없이 돌고, 시간은 `update` 로만 흐르므로 결정적이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;

    /**
     * @brief 체력 설정입니다. 속도는 초당 양, 비율은 0..1 입니다. 재생 속도가 0 이면 재생하지 않습니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `HealthStateMachine::initialize` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_GAME_API HealthRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _maxShield{ 0.0f }; ///< 체력보다 먼저 깎이는 실드 · 방탄(0 = 없음)
        PROPERTY( Min = 0.0, Units = s )
        Duration _shieldRegenDelay{ Duration::fromSeconds( 3 ) }; ///< 마지막 피해 뒤 이만큼 지나야 실드가 찬다
        PROPERTY( Min = 0.0 )
        float32 _shieldRegenRate{ 0.0f }; ///< 초당 실드 회복
        PROPERTY( Min = 0.0, Units = s )
        Duration _healthRegenDelay{ Duration::fromSeconds( 5 ) }; ///< 마지막 피해 뒤 이만큼 지나야 체력이 찬다
        PROPERTY( Min = 0.0 )
        float32 _healthRegenRate{ 0.0f }; ///< 초당 체력 회복
        PROPERTY( Min = 0.0 )
        float32 _downedHealth{ 100.0f }; ///< 기절 상태의 출혈 체력(이것이 0 이 되면 죽는다)
        PROPERTY( Min = 0.0 )
        float32 _bleedoutRate{ 5.0f }; ///< 기절 중 초당 줄어드는 출혈 체력(부활 받는 동안은 멈춘다)
        PROPERTY( Min = 0.0, Units = s )
        Duration _reviveTime{ Duration::fromSeconds( 5 ) }; ///< 배율 1 로 살리는 데 걸리는 시간
        PROPERTY( Min = 0.01, Max = 1.0 )
        float32 _reviveHealthRatio{ 0.3f }; ///< 살아난 뒤 체력 = 최대 × 이 비율
        PROPERTY( Min = 0.0, Units = s )
        Duration _invulnerableAfterRevive{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0 )
        float32 _poiseMax{ 0.0f }; ///< 경직 · 다운 게이지(0 = 경직 없음). 0 까지 깎이면 경직 붕괴
        PROPERTY( Min = 0.0, Units = s )
        Duration _poiseRegenDelay{ Duration::fromSeconds( 2 ) }; ///< 마지막 경직 피해 뒤 이만큼 지나야 찬다
        PROPERTY( Min = 0.0 )
        float32 _poiseRegenRate{ 0.0f }; ///< 초당 경직 게이지 회복
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _poiseRegenLowHealthScale{ 1.0f }; ///< 체력이 0 에 가까울 때의 회복 배율(세키로의 체간). 가득 찬 체력에서는 1 이고 그 사이는 비례한다
        PROPERTY( Min = 0.0, Units = s )
        Duration _poiseBreakDuration{ Duration::fromSeconds( 1 ) }; ///< 붕괴(비틀거림, 다운) 시간. 끝나면 게이지가 가득 찬다
        PROPERTY( Min = 0 )
        int32 _maxDownCount{ 0 }; ///< 이 횟수만큼 기절한 뒤 치명타는 바로 죽음(0 = 제한 없음)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDownedEnabled{ SW_FALSE }; ///< 치명타에 바로 죽지 않고 기절(배틀로얄 기절 · DBD 빈사)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDamageInterruptsRevive{ SW_TRUE }; ///< 부활 받는 중에 맞으면 부활이 끊긴다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bKeepReviveProgress{ SW_FALSE }; ///< 끊겨도 진행을 남긴다(DBD 치료). 아니면 처음부터 다시 한다(배틀로얄)

        /** @brief 최대 체력만 정한 설정입니다. 실드 · 재생 · 기절 · 경직이 없는 몸이다(나머지 칸은 선언의 기본값). */
        [[nodiscard]] static HealthRules fromMaxHealth( float32 maxHealth )
        {
            HealthRules rules;
            rules._maxHealth = maxHealth;
            return rules;
        }
    };

    /** @brief 체력 상태입니다. 리플렉션 열거(상태 칸 `HealthStateMachine::_state` 가 값으로 싣는다)입니다. */
    ENUM()
    enum class LifeState : uint8
    {
        Alive  ENUMERATOR( Text = "alive" ) = 0,
        Downed ENUMERATOR( Text = "downed" ), ///< 기절이나 빈사. 출혈 체력이 줄고 부활을 기다린다
        Dead   ENUMERATOR( Text = "dead" ),
    };

    /** @brief 체력 알림(이벤트)의 종류입니다. */
    ENUM()
    enum class HealthEventType : uint8
    {
        Damaged = 0,       ///< `_amount` = 실드 + 체력(또는 출혈 체력) 피해
        ShieldBroken,      ///< 실드가 0 이 됐다
        Healed,            ///< `_amount` = 실제로 찬 체력
        Downed,            ///< 기절했다
        ReviveStarted,     ///< `_instigatorID` = 살리는 쪽
        ReviveInterrupted, ///< 맞아서 부활이 끊겼다(`stopRevive` 로 그만둔 것은 알리지 않는다)
        Revived,           ///< `_instigatorID` = 살린 쪽
        Died,              ///< `_instigatorID` = 마지막으로 때린 쪽(출혈사면 기절시킨 쪽)
        PoiseBroken,       ///< 경직 붕괴. 게임이 비틀거림이나 다운 애니메이션을 재생한다
        PoiseRecovered,    ///< 붕괴가 끝나 게이지가 가득 찼다
        Count,
    };

    /** @brief 체력 알림 하나입니다. */
    struct HealthEvent
    {
        float32         _amount{ 0.0f };
        optional<int32> _instigatorID{}; ///< 없으면 환경(자기장 · 낙사)이나 회복
        HealthEventType _type{ HealthEventType::Damaged };
    };

    /** @brief `applyDamage` 한 번의 결과입니다. */
    struct HealthDamageResult
    {
        float32 _shieldAbsorbed{ 0.0f }; ///< 실드가 받은 양
        float32 _healthDamage{ 0.0f };   ///< 체력(기절 중이면 출혈 체력)이 받은 양
        uint8   _bIgnored{ SW_FALSE };   ///< 무적 · 죽음이라 아무 일도 없었다
        uint8   _bShieldBroken{ SW_FALSE };
        uint8   _bDowned{ SW_FALSE };
        uint8   _bDied{ SW_FALSE };
        uint8   _bPoiseBroken{ SW_FALSE };
    };

    /**
     * @class HealthStateMachine
     * @brief 한 개체의 체력입니다. 피해는 실드, 체력 순서로 깎이고, 체력이 0 이 되면 설정에 따라 기절하거나 죽습니다.
     * @details 넘친 피해는 실드에서 체력으로 넘어가지만, 체력에서 출혈 체력으로는 넘어가지 않는다. 기절한 순간의 한 방이 바로 죽이지 않게 하려는 것이다.
     *          기절 중에는 실드, 재생, 경직이 멈추고 `heal` 도 듣지 않는다. 복원하는 길은 부활(`startRevive`) 하나뿐이다.
     *          부활은 여럿이 함께 살릴 수 있도록 속도 배율을 받는다. `startRevive` 를 다시 부르면 배율만 바뀐다.
     *          상태는 모두 리플렉션 상태 칸이다. 남은 시간(`Countdown`)은 값 형식의 코덱으로, 마지막 가해자(`optional`)는 원소 0 · 1 개 시퀀스로 실린다.
     *          그래서 주인 컴포넌트의 상태 칸으로 들어가면 오브젝트 스냅숏 · 상태 해시도 같은 칸을 싣는다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API HealthStateMachine
    {
    public:
        REFLECT_BODY();

        /** @brief 기본 설정(`HealthRules{}`, 범위 안)으로 가득 찬 상태입니다. 다른 설정은 `initialize` 로 줍니다. */
        HealthStateMachine();

        /**
         * @brief 설정을 두고 가득 찬 상태로 시작합니다. 죽음, 기절 횟수, 알림도 비웁니다.
         * @details 범위 밖 값(`HealthRules` 의 `PROPERTY( Min · Max )`)은 오류를 남기고 거절하며 false 를 반환한다. 거절하면 상태는 그대로이다. 값을 조용히 맞추지 않는다.
         */
        [[nodiscard]] bool initialize( const HealthRules& settings );
        /**
         * @brief 설정만 바꾸고 상태(체력 · 기절 · 남은 시간)는 둡니다. 상태 칸을 읽어 되살린 개체가 데이터의 설정을 다시 받을 때 `initialize` 대신 부릅니다.
         * @return 범위 밖 설정이거나 지금 체력 · 실드 · 출혈 체력이 새 상한을 넘으면 오류를 남기고 false 이며 그대로입니다(상태 바이트 읽기의 칸 사이 검사와 같다).
         */
        [[nodiscard]] bool replaceSettings( const HealthRules& settings );
        /** @brief 지금 설정 그대로 처음 상태로 되돌립니다(가득 찬 체력, 기절 횟수와 알림을 비움). 설정을 새로 받지 않으므로 실패하지 않습니다. 이미 `initialize` 한 개체를 다시 쓸 때 부릅니다. */
        void reset();
        /** @brief 같은 설정으로 가득 찬 상태로 복원합니다(리스폰). 기절 횟수는 남기며, 지우려면 `resetDownCount` 를 부릅니다. */
        void respawn();
        /**
         * @brief 최대 체력을 바꿉니다. 하트 그릇, 레벨 업, 장비가 쓰며, 상태와 알림과 기절 횟수는 그대로입니다.
         * @param bFill 살아 있으면 새 최대까지 채운다(젤다의 하트 그릇). 아니면 지금 체력을 새 최대로 자르기만 한다.
         */
        void setMaxHealth( float32 maxHealth, bool bFill );

        /**
         * @brief 피해를 줍니다. @p amount 는 실드 → 체력 순서, @p poiseDamage 는 경직 게이지에 갑니다.
         * @param instigatorID 때린 쪽이다. 게임이 정한 번호이며 알림과 죽음 귀속에 실린다. 없으면 환경이다.
         */
        HealthDamageResult applyDamage( float32 amount, float32 poiseDamage = 0.0f, const optional<int32>& instigatorID = nullopt );
        /** @brief 체력을 최대까지 채웁니다. 살아 있을 때만 채우며, 실제로 찬 양을 반환합니다. */
        float32 heal( float32 amount );
        /** @brief 실드를 최대까지 채웁니다(실드 전지). 살아 있을 때만 채우며, 실제로 찬 양을 반환합니다. */
        float32 addShield( float32 amount );
        /** @brief 시간을 흘립니다. 무적 시간, 실드, 체력, 경직이 재생하고, 기절 중이면 출혈과 부활이 진행됩니다. */
        void update( GameSeconds frameTime );

        /**
         * @brief 기절한 개체를 살리기 시작합니다. 기절 상태가 아니면 false 입니다.
         * @param speedScale 진행 배율이다. 둘이 살리면 2 처럼 게임이 정한다. 이미 살리는 중이면 배율과 살리는 쪽만 바뀐다.
         */
        [[nodiscard]] bool startRevive( int32 reviverID, float32 speedScale = 1.0f );
        /** @brief 살리기를 그만둡니다. 살리는 쪽이 떠났을 때 부르며, 진행은 `_bKeepReviveProgress` 에 따릅니다. */
        void stopRevive();
        /** @brief @p duration 동안 피해를 받지 않습니다. 이미 남은 시간보다 길 때만 늘립니다. */
        void setInvulnerable( Duration duration );
        /**
         * @brief 시간 없이 피해를 받지 않게 켜거나 끕니다(치트 `cheat.shooter.god`). `kill` 은 막지 않습니다(낙사 · 존 밖).
         * @details 개발 도구의 스위치라 상태 바이트(`writeState`)에 싣지 않고, 리스폰 · 상태 복원 뒤에도 그대로입니다.
         */
        void setDamageImmune( bool bImmune ) { _bDamageImmune = bImmune ? SW_TRUE : SW_FALSE; }
        bool isDamageImmune() const { return _bDamageImmune == SW_TRUE; }
        /**
         * @brief 지금 들어오는 피해가 아무 일도 일으키지 않으면 true 입니다(죽음 · 무적 시간 · 피해 면역). `applyDamage` 가 `_bIgnored` 로 돌려주는 판정과 같고,
         *        맞는 쪽의 규칙(가드 스태미나 · 피격 연출 · 소리)이 피해를 적용하기 전에 물을 수 있게 한다 — 막힌 피격에 연출만 나가는 일을 막는다.
         */
        bool shouldIgnoreDamage() const { return _state == LifeState::Dead || isInvulnerable() || isDamageImmune(); }
        /** @brief 상태를 가리지 않고 죽입니다. 낙사, 존 밖, 갈고리 희생에 씁니다. 이미 죽었으면 아무 일도 없습니다. */
        void kill( optional<int32> instigatorID = nullopt );
        void resetDownCount() { _downCount = 0; }
        /** @brief 쌓인 알림을 @p outListEvent 뒤에 붙이고 비웁니다. */
        void pollEvents( vector<HealthEvent>& outListEvent );
        /** @brief 쌓인 알림을 꺼내지 않고 버립니다. 알림을 쓰지 않는 쪽이 받을 목록을 만들어 복사하지 않도록 둔 함수입니다. */
        void discardEvents() { _eventBuffer.clear(); }

        const HealthRules& getSettings() const { return _settings; }
        LifeState          getState() const { return _state; }
        bool               isAlive() const { return _state == LifeState::Alive; }
        bool               isDowned() const { return _state == LifeState::Downed; }
        bool               isDead() const { return _state == LifeState::Dead; }
        float32            getHealth() const { return _health; }
        float32            getHealthRatio() const;
        float32            getShield() const { return _shield; }
        float32            getDownedHealth() const { return _downedHealth; }
        int32              getDownCount() const { return _downCount; }
        bool               isReviving() const { return _bReviving == SW_TRUE; }
        int32              getReviverID() const { return _reviverID; }
        /** @brief 부활 진행 0..1 입니다. */
        float32 getReviveProgress() const;
        bool    isInvulnerable() const { return _invulnerable.isActive(); }
        float32 getPoise() const { return _poise; }
        bool    isPoiseBroken() const { return _poiseBreak.isActive(); }

        /**
         * @brief 체력, 보호막, 다운, 강인도, 무적, 부활 진행, 상태를 씁니다. 설정은 `initialize` 의 것이고, 알림은 이미 일어난 일이라 싣지 않으며 읽을 때 비웁니다.
         *        `writeState` 의 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /**
         * @brief 읽기 검사입니다(체력 · 실드 · 출혈 체력은 설정의 상한 이하). 체력을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다.
         * @details 설정을 받은 적 없는 개체(상태의 목록을 읽으며 새로 만든 원소)는 상한을 모르므로 통과시킨다. 주인은 읽은 뒤 `replaceSettings` 로 설정을 걸고, 상한은 거기서 본다.
         */
        void validateRead( ValidationContext& context ) const;

    private:
        /** @brief 범위를 본 뒤의 설정으로 상태를 비웁니다(`initialize` 와 기본 생성자가 부른다). */
        void applySettings( const HealthRules& settings );
        void enterDowned( optional<int32> instigatorID );
        void enterDead( optional<int32> instigatorID );
        void finishRevive();
        /** @brief 살리는 중인 상태(깃발 · 살리는 쪽 · 배율)를 지우고, @p bKeepProgress 가 아니면 진행도 0 으로 둡니다. */
        void clearRevive( bool bKeepProgress );
        void pushEvent( HealthEventType type, float32 amount, optional<int32> instigatorID );

    private:
        PROPERTY( Transient )
        HealthRules _settings;
        PROPERTY( Transient )
        NotificationBuffer<HealthEvent> _eventBuffer;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _health{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _shield{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _downedHealth{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _poise{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _timeSinceDamage{ 0.0f }; ///< 마지막 피해 뒤 지난 시간(재생 지연)
        PROPERTY( RuntimeState, Min = 0 )
        float32 _timeSincePoiseDamage{ 0.0f }; ///< 마지막 경직 피해 뒤 지난 시간
        PROPERTY( RuntimeState )
        Countdown _poiseBreak{};
        PROPERTY( RuntimeState )
        Countdown _invulnerable{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _reviveElapsed{ 0.0f }; ///< 배율을 곱해 쌓인 부활 시간
        PROPERTY( RuntimeState, Min = 0 )
        float32 _reviveSpeedScale{ 1.0f }; ///< 음수면 부활이 거꾸로 가 끝나지 않는다(setter 와 같이 0 이상)
        PROPERTY( RuntimeState )
        int32 _reviverID{ constant::invalid_index::kInt32 };
        PROPERTY( RuntimeState )
        optional<int32> _lastInstigatorID{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _downCount{ 0 };
        PROPERTY( RuntimeState )
        LifeState _state{ LifeState::Alive };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bReviving{ SW_FALSE };
        PROPERTY( Transient )
        uint8 _bDamageImmune; ///< `setDamageImmune` — 상태 바이트에 싣지 않는다
        PROPERTY( Transient )
        uint8 _bSettingsGiven{ SW_FALSE }; ///< 주인이 설정을 줬다. 아니면(목록을 읽으며 새로 만든 원소) 상한을 몰라 읽기 검사를 `replaceSettings` 로 미룬다
    };
} // namespace sw
