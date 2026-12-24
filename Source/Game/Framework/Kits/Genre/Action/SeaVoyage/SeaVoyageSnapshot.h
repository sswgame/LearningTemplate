/**
 * @file SeaVoyageSnapshot.h
 * @brief 항해 한 판의 호스트 권위 상태입니다 — 두 배의 자세 · 칸 피해 · 침수 · 선원, 갑판 위의 사람, 포탄, 잠수, 골드 · 강화.
 * @details 바이트는 스키마 결합형(B, `LayoutSerializer`)이고 범위 밖 정수 · 상한을 넘는 목록은 쓰기 · 읽기가 실패합니다. 갑판 위의 사람은 배 로컬 좌표라
 *          배가 달려도 값이 거의 바뀌지 않습니다(언리얼 `MovementBase` 상대 좌표 복제). 게임이 넷 메시지 본문으로 싣습니다(허브 `HubMatchNetMessage`).
 *          필드 순서가 와이어 형식입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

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
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
    /** @brief 한 걸음의 판 전체 상태입니다. */
    REFLECT()
    struct SW_KIT_API SeaVoyageSnapshot
    {
        REFLECT_BODY();
        static constexpr uint32 kMaxBalls = 64;

        PROPERTY()
        uint32 _tick{ 0 };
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
    };
} // namespace sw
