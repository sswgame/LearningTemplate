/**
 * @file BattleRoyaleZone.h
 * @brief 자기장입니다. 단계마다 다음 원을 지금 원 안에서 시드 난수로 고르고(맵 경계와 금지 지형 콜백을 확인), 기다렸다가 줄이며, 위치마다 안과 밖 여부와 피해를 답합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class BitWriter;
    class ValidationContext;

    /**
     * @class IBattleRoyaleZoneQuery
     * @brief 다음 원 중심이나 보급 상자 위치로 쓸 수 있는 땅인지 게임이 답합니다(물과 산꼭대기는 금지). 맵 경계는 자기장이 따로 확인합니다.
     */
    class IBattleRoyaleZoneQuery
    {
    public:
        IBattleRoyaleZoneQuery()          = default;
        virtual ~IBattleRoyaleZoneQuery() = default;

        IBattleRoyaleZoneQuery( const IBattleRoyaleZoneQuery& )            = default;
        IBattleRoyaleZoneQuery& operator=( const IBattleRoyaleZoneQuery& ) = default;

        virtual bool isZoneCenterAllowed( const float2& position ) const = 0;
    };
} // namespace sw

namespace sw
{
    /** @brief 자기장의 지금 단계입니다. */
    ENUM()
    enum class BattleRoyaleZoneStage : uint8
    {
        Waiting = 0, ///< 다음 원이 드러나 있고 아직 줄지 않는다
        Shrinking,   ///< 지금 원이 다음 원으로 보간되는 중이다
        Final        ///< 마지막 원이다(더 줄지 않는다)
    };

    /** @brief 자기장에서 생긴 일입니다. */
    struct BattleRoyaleZoneEvent
    {
        ENUM()
        enum class Kind : uint8
        {
            NextZoneRevealed = 0, ///< _phase 단계의 다음 원이 정해졌다(앞 단계가 다 줄었다)
            ShrinkStarted,
            FinalZone ///< 마지막 단계까지 다 줄었다
        };
        float2  _center{};
        float32 _radius{ 0.0f };
        int32   _phase{ 0 };
        Kind    _kind{ Kind::NextZoneRevealed };
    };
} // namespace sw

namespace sw
{
    /**
     * @class BattleRoyaleZone
     * @brief 원 하나(중심과 반지름)와 다음 원입니다. 맵은 [0, mapSize]² 정사각형이고 좌표는 수평면(x, z → float2)입니다.
     * @details 다음 원은 항상 지금 원 안에 통째로 들어간다. 중심은 지금 중심에서 (R − r) 안의 원판에서 고르고, 그 원이 맵 안에 있고 지형 콜백이 허락할 때까지 `_centerAttempts` 번 시도한다(다 실패하면 지금 중심을 쓴다).
     *          줄어드는 동안 중심과 반지름은 선형 보간한다. 피해는 원 밖에서만 받고, 지금 단계의 초당 피해를 쓴다.
     *          시간은 `update` 로만 흐르고 난수는 시드 하나로 만들므로, 같은 시드면 같은 원이 나온다.
     *          원 상태 칸은 선언 하나(`RuntimeState` · `Replicated` · 범위)가 세이브와 넷의 배치 · 순서 · 거절 규칙이다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_KIT_API BattleRoyaleZone
    {
    public:
        REFLECT_BODY();

        BattleRoyaleZone();

        /** @brief 읽은 단계가 설정에 있는지 봅니다(`isPhaseValid`). 판(`BattleRoyaleMatch`)이 자기장을 안쪽 구조체 칸으로 실어도 같은 검사가 돈다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)입니다. 읽기 전의 알림을 비웁니다. */
        static void discardEventsAfterRead( void* pZone );

        /**
         * @brief 설정, 맵 크기, 시드, 지형(빌려 옴 — 자기장보다 오래 산다)을 설정하고, 첫 원을 맵 중심에 놓은 뒤 첫 단계의 다음 원을 고릅니다.
         * @details @p mapSize 가 1 미만이면 오류를 남기고 false 입니다(맞추지 않습니다).
         */
        [[nodiscard]] bool initialize( const BattleRoyaleZoneDef& settings, float32 mapSize, uint32 seed, const IBattleRoyaleZoneQuery& terrain );
        void               update( float32 deltaTime );

        bool isInside( const float2& position ) const;
        /** @brief 원 가장자리 밖으로 나간 거리를 반환합니다(안이면 0). */
        float32 computeDistanceOutside( const float2& position ) const;
        /** @brief 그 위치에서 지금 받는 초당 피해를 반환합니다(안이면 0). */
        float32 computeDamagePerSecond( const float2& position ) const;
        /** @brief 지금 원 안이고 맵 안이며 지형이 허락하는 무작위 위치를 고릅니다(보급 상자). 못 찾으면 원 중심을 주고 false 를 반환합니다. */
        [[nodiscard]] bool pickPointInside( DeterministicRandom32& random, float2& outPosition ) const;
        void               pollEvents( vector<BattleRoyaleZoneEvent>& outListEvent );

        /** @brief 네트워크용으로 원 상태(`Replicated` 칸)를 씁니다(설정과 시드는 양쪽이 같다고 가정합니다). 선언 범위 밖 값이면 false 이고 @p writer 에 쓰다 만 비트가 남습니다. */
        [[nodiscard]] bool writeState( BitWriter& writer ) const;
        /** @brief 네트워크용으로 `writeState` 가 쓴 값을 읽습니다. 값이 선언 범위 밖이거나 설정에 없는 단계면 상태를 바꾸지 않고 false 를 반환합니다. */
        [[nodiscard]] bool readState( BitReader& reader );
        /**
         * @brief 세이브(`Archive`)에 원 상태와 난수 상태(`RuntimeState` 칸)를 싣습니다. 넷은 시드를 양쪽이 같다고 보고 난수를 싣지 않지만, 세이브는 다음 원을 같은 수열로 골라야 합니다.
         *        설정과 지형은 `initialize` 에서 받은 것이고, 알림은 읽을 때 비웁니다. 바이트가 잘렸거나 값이 선언 범위 밖이거나 설정에 없는 단계면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_REFLECTED_STATE_IO()

        const float2&         getCenter() const { return _center; }
        float32               getRadius() const { return _radius; }
        const float2&         getNextCenter() const { return _nextCenter; }
        float32               getNextRadius() const { return _nextRadius; }
        BattleRoyaleZoneStage getStage() const { return _stage; }
        /** @brief 지금 단계(기다림 또는 줄어듦)가 끝날 때까지 남은 시간(초)입니다. */
        float32 getStageRemaining() const { return _stageRemaining.getRemaining(); }

    private:
        bool isCenterAllowed( const float2& center, float32 radius ) const;
        /** @brief 지금 원 안(반지름 @p diskRadius)에서 반지름 @p zoneRadius 의 원 중심이 될 수 있는 점을 시도 횟수만큼 뽑습니다. 못 찾으면 지금 중심을 주고 false 입니다. */
        bool                            pickAllowedCenter( DeterministicRandom32& random, float32 diskRadius, float32 zoneRadius, float2& outPosition ) const;
        void                            beginPhase( int32 phaseIndex );
        const BattleRoyaleZonePhaseDef* findPhase() const;
        void                            pushEvent( BattleRoyaleZoneEvent::Kind kind );
        /** @brief 읽은 단계가 설정에 있고 남은 시간이 0 이상 유한한지 봅니다. 마지막이 아닌 단계는 그 단계의 정의가 있어야 합니다(남은 시간 밖의 수의 범위는 칸 선언이 본다). */
        bool isPhaseValid() const;

    private:
        PROPERTY( Transient )
        BattleRoyaleZoneDef _settings;
        PROPERTY( Transient )
        NotificationBuffer<BattleRoyaleZoneEvent> _eventBuffer;
        const IBattleRoyaleZoneQuery*             _pTerrain;
        PROPERTY( Transient )
        float32 _mapSize;
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{}; ///< 세이브만 싣는다(`Replicated` 가 아니다)

        // 실수의 범위는 NaN · 무한대를 거절하는 경계다(바이트는 실수 비트 그대로). 음수 남은 시간은 `update` 의 시간을 늘리고 음수 반지름은 모두를 원 밖으로 만든다.
        PROPERTY( RuntimeState, Replicated, Min = 0, Max = 1024 )
        int32 _phaseIndex{ 0 };
        PROPERTY( RuntimeState, Replicated )
        BattleRoyaleZoneStage _stage{ BattleRoyaleZoneStage::Final };
        PROPERTY( RuntimeState, Replicated ) // 범위 검사가 Countdown 을 읽지 못해 범위는 `isPhaseValid` 가 본다
        Countdown _stageRemaining{};
        PROPERTY( RuntimeState, Replicated, Min = -1000000000, Max = 1000000000 )
        float2 _center{};
        PROPERTY( RuntimeState, Replicated, Min = 0, Max = 1000000000 )
        float32 _radius{ 0.0f };
        PROPERTY( RuntimeState, Replicated, Min = -1000000000, Max = 1000000000 )
        float2 _fromCenter{}; ///< 줄기 시작할 때의 원
        PROPERTY( RuntimeState, Replicated, Min = 0, Max = 1000000000 )
        float32 _fromRadius{ 0.0f };
        PROPERTY( RuntimeState, Replicated, Min = -1000000000, Max = 1000000000 )
        float2 _nextCenter{};
        PROPERTY( RuntimeState, Replicated, Min = 0, Max = 1000000000 )
        float32 _nextRadius{ 0.0f };
    };
} // namespace sw
