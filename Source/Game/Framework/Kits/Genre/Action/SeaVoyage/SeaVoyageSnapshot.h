/**
 * @file SeaVoyageSnapshot.h
 * @brief 항해 한 판의 호스트 권위 상태입니다 — 두 배의 자세 · 칸 피해 · 침수 · 선원, 갑판 위의 사람, 포탄, 잠수, 골드 · 강화.
 * @details 바이트는 스키마 결합형(B, `LayoutSerializer`)이고 범위 밖 정수 · 상한을 넘는 목록은 쓰기 · 읽기가 실패합니다. 갑판 위의 사람은 배 로컬 좌표라
 *          배가 달려도 값이 거의 바뀌지 않습니다(언리얼 `MovementBase` 상대 좌표 복제). 게임이 넷 메시지 본문으로 싣습니다(허브 `HubMatchNetMessage`).
 *          필드 순서가 와이어 형식입니다. 거꾸로 클라이언트 선원의 조작은 `SeaCrewInput` 이 싣습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 갑판 위의 한 사람입니다(배 로컬). */
    REFLECT()
    struct SeaFighterSnapshot
    {
        REFLECT_BODY();
        PROPERTY( Step = 0.01, Min = -64, Max = 64 )
        float32 _deckX{ 0.0f };
        PROPERTY( Step = 0.01, Min = -64, Max = 64 )
        float32 _deckY{ 0.0f };
        PROPERTY( Step = 0.01, Min = -16, Max = 16 )
        float32 _velocityX{ 0.0f };
        PROPERTY( Step = 0.01, Min = -16, Max = 16 )
        float32 _velocityY{ 0.0f };
        PROPERTY( Step = 0.001, Min = -1, Max = 1 )
        float32 _facingX{ 0.0f };
        PROPERTY( Step = 0.001, Min = -1, Max = 1 )
        float32 _facingY{ 1.0f };
        PROPERTY( Step = 0.1, Min = 0, Max = 10000 )
        float32 _health{ 0.0f };
    };

    /** @brief 선체 칸 하나입니다. */
    REFLECT()
    struct SeaSectionSnapshot
    {
        REFLECT_BODY();
        PROPERTY( Step = 0.001, Min = 0, Max = 1 )
        float32 _damage{ 0.0f };
        PROPERTY( Step = 0.001, Min = 0, Max = 1 )
        float32 _water{ 0.0f };
    };

    /** @brief 배 한 척입니다. */
    REFLECT()
    struct SeaShipSnapshot
    {
        REFLECT_BODY();
        static constexpr uint32 kMaxSections = 6; ///< `SeaShip::kSectionCount` 와 같다(.cpp 가 컴파일 때 견준다)
        static constexpr uint32 kMaxCrew     = 64;
        PROPERTY( Step = 0.01, Min = -100000, Max = 100000 )
        float32 _x{ 0.0f };
        PROPERTY( Step = 0.01, Min = -100000, Max = 100000 )
        float32 _z{ 0.0f };
        PROPERTY( Step = 0.001, Min = -1, Max = 1 )
        float32 _forwardX{ 0.0f };
        PROPERTY( Step = 0.001, Min = -1, Max = 1 )
        float32 _forwardZ{ 1.0f };
        PROPERTY( Step = 0.01, Min = -64, Max = 64 )
        float32 _speed{ 0.0f };
        PROPERTY( MaxCount = kMaxSections )
        vector<SeaSectionSnapshot> _listSection{};
        PROPERTY( MaxCount = kMaxCrew )
        vector<SeaFighterSnapshot> _listCrew{};
    };

    /** @brief 날아가는 포탄 하나입니다. */
    REFLECT()
    struct SeaBallSnapshot
    {
        REFLECT_BODY();
        PROPERTY( Step = 0.01, Min = -100000, Max = 100000 )
        float32 _fromX{ 0.0f };
        PROPERTY( Step = 0.01, Min = -100000, Max = 100000 )
        float32 _fromZ{ 0.0f };
        PROPERTY( Step = 0.01, Min = -100000, Max = 100000 )
        float32 _toX{ 0.0f };
        PROPERTY( Step = 0.01, Min = -100000, Max = 100000 )
        float32 _toZ{ 0.0f };
        PROPERTY( Step = 0.01, Min = 0, Max = 60 )
        float32 _time{ 0.0f };
        PROPERTY( Step = 0.01, Min = 0, Max = 60 )
        float32 _flightTime{ 1.0f };
    };

    /** @brief 한 걸음의 판 전체 상태입니다. */
    REFLECT()
    struct SW_KIT_API SeaVoyageSnapshot
    {
        REFLECT_BODY();
        static constexpr uint32 kMaxBalls = 64;

        PROPERTY()
        uint32 _tick{ 0 }; ///< 보낸 차례
        PROPERTY()
        uint32 _serverTick{ 0 }; ///< 보낸 때의 월드 서버 틱(`SceneNetContextSubsystem::getServerTick`). 받은 쪽이 이 시각으로 배와 갑판 위의 사람을 잇는다
        PROPERTY()
        SeaShipSnapshot _player{};
        PROPERTY()
        SeaShipSnapshot _enemy{};
        PROPERTY( MaxCount = SeaShipSnapshot::kMaxCrew )
        vector<SeaFighterSnapshot> _listBoarder{};
        PROPERTY( MaxCount = kMaxBalls )
        vector<SeaBallSnapshot> _listBall{};
        PROPERTY()
        SeaFighterSnapshot _fighter{}; ///< 플레이어
        PROPERTY( Step = 0.001, Min = 0, Max = 1 )
        float32 _breath{ 1.0f };
        PROPERTY( Step = 0.01, Min = 0, Max = 1000 )
        float32 _diveDepth{ 0.0f };
        PROPERTY( Min = 0, Max = 1000000000 )
        int32 _gold{ 0 };
        PROPERTY( Min = 0, Max = 255 )
        int32 _upgradeCount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bBoarding{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bRaided{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCaptured{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDiving{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bBiting{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bOtherWalking{ SW_FALSE }; ///< 받는 선원이 아닌 사람의 걷기가 지금 플레이어를 움직인다. 아래와 함께 연결마다 다르다(`SeaVoyageGameModeComponent::writeCrewReply`)
        PROPERTY()
        uint32 _inputAck{ 0 }; ///< 플레이어의 자리가 치른, 받는 선원의 예측 틱(`NetInputAck::computeTick`). 0 은 아직 그 선원의 조작을 받지 않았다
    };

    /**
     * @brief 클라이언트 선원이 호스트에 올리는 조작입니다. 축 · 돛은 지금 값, 깃발은 지난 번 보낸 뒤 눌린 것입니다.
     * @details 호스트 판이 배를 몰고 이 조작을 자기 조작과 합칩니다(`SeaVoyageGameModeComponent::applyCrewInput`). Sea of Thieves 처럼 선원 누구나 조타 · 돛 · 닻 · 대포를 잡습니다.
     *          shortcut: 갑판의 사람은 하나라 두 조작의 걷기가 한 사람을 움직인다. 선원마다 몸을 세울 때 선원 번호 칸을 늘린다.
     */
    REFLECT()
    struct SeaCrewInput
    {
        REFLECT_BODY();
        static constexpr float32 kStickStep = 0.05f; ///< 축 네 칸의 `Step`

        PROPERTY()
        uint32 _tick{ 0 }; ///< 보낸 때의 예측 틱(`NetSelfPose::getTick`). 호스트는 자리와 함께 돌려주기만 한다
        PROPERTY( Step = 0.05, Min = -1, Max = 1 )
        float32 _walkX{ 0.0f };
        PROPERTY( Step = 0.05, Min = -1, Max = 1 )
        float32 _walkY{ 0.0f };
        PROPERTY( Step = 0.05, Min = -1, Max = 1 )
        float32 _helmX{ 0.0f };
        PROPERTY( Step = 0.05, Min = -1, Max = 1 )
        float32 _helmY{ 0.0f };
        PROPERTY( Step = 0.01, Min = -1, Max = 1 )
        float32 _trimDelta{ 0.0f };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAttack{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bFire{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDock{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDive{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bFish{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bUpgrade{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAnchor{ SW_FALSE };

        /** @brief 축 값을 길이 1 안으로 자릅니다(바깥에서 온 값이라 호스트도 다시 자른다). */
        static float2 clampStick( const float2& stick )
        {
            const float32 length = stick.getLength();
            return length > 1.0f ? stick * ( 1.0f / length ) : stick;
        }
        /** @brief 축을 잡고 있으면 true 입니다. */
        static bool isStickHeld( const float2& stick ) { return stick.getLengthSquared() > MathUtil::kEpsilon; }
        /** @brief 호스트 조작이 있으면 그것, 없으면 선원 조작입니다. */
        static float2 mergeStick( const float2& local, const float2& crew ) { return isStickHeld( local ) ? local : crew; }

        /** @brief 호스트가 쓰는 걷기입니다(양자화한 축을 다시 자른 값). 자기 몸 예측이 호스트와 같은 값으로 걷습니다. */
        float2 computeWalk() const { return clampStick( float2{ MathUtil::round( _walkX / kStickStep ) * kStickStep, MathUtil::round( _walkY / kStickStep ) * kStickStep } ); }
        float2 getHelm() const { return float2{ _helmX, _helmY }; }
        /** @brief 한 번짜리 명령이나 돛 조정이 있으면 true 입니다. */
        bool hasCommand() const { return ( _bAttack | _bFire | _bDock | _bDive | _bFish | _bUpgrade | _bAnchor ) != 0 || _trimDelta != 0.0f; }
        /** @brief 축 값이 실리는 양자화 칸 번호입니다(`Step`). */
        static int32 quantizeStick( float32 value ) { return MathUtil::roundToInt<int32>( value / kStickStep ); }
        /**
         * @brief 두 입력의 축이 다르면 true 입니다. 양자화한 값으로 견준다 — 호스트가 받는 값이 같으면 같다(`BossRaidMemberInput::isSameAs` 와 같은 판정).
         * @details 날 값을 허용 오차로 견주면 한 칸 안에서 떨리는 스틱이 프레임마다 "새 입력" 이 되어 같은 바이트를 다시 보내고, 칸 경계를 오차 안에서 넘은 값은 보내지 않는다.
         */
        bool hasDifferentStick( const SeaCrewInput& other ) const
        {
            const bool bSameWalk = quantizeStick( _walkX ) == quantizeStick( other._walkX ) && quantizeStick( _walkY ) == quantizeStick( other._walkY );
            const bool bSameHelm = quantizeStick( _helmX ) == quantizeStick( other._helmX ) && quantizeStick( _helmY ) == quantizeStick( other._helmY );
            return bSameWalk == false || bSameHelm == false;
        }
    };
} // namespace sw
