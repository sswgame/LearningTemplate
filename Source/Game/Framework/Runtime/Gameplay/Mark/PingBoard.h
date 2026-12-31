/**
 * @file PingBoard.h
 * @brief 한 플레이어가 세운 표식(핑)의 규칙입니다: 종류, 수명, 개수 상한, 도배 제한, 같은 자리 다시 누르면 지우기.
 * @details 에이펙스 레전드의 상황 핑 휠과 같은 자리를 다시 눌러 거두는 방식, 몬스터 헌터 월드의 개수 제한 표식을 빌렸다. 씬 · 화면을 모른다(서버도 같은 규칙을 돌릴 수 있다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 표식의 종류입니다. 핑 휠의 칸 차례와 같습니다. */
    ENUM()
    enum class PingType : uint8
    {
        Enemy = 0,
        Danger,
        Move,
        Help,
        Item,
        Count,
    };

    /** @struct MarkRules @brief 표식 규칙(데이터)입니다. */
    REFLECT()
    struct SW_GAME_API MarkRules
    {
        REFLECT_BODY();

        /** @brief 표식판 하나에 세울 수 있는 상한. 팀 표식 상태 본문(`PartyMarkStateBody`)의 크기가 이 수에서 나옵니다. */
        static constexpr int32 kMaxBoardMark = 8;

        PROPERTY( Units = s )
        Duration _lifetime{ Duration::fromSeconds( 10.0f ) };
        PROPERTY( Units = s )
        Duration _cooldown{ Duration::fromSeconds( 0.5f ) }; ///< 표식을 세우거나 거둔 뒤 다음까지(도배 제한)
        PROPERTY( Min = 1, Max = MarkRules::kMaxBoardMark )
        int32 _maxMarks{ 3 }; ///< 넘으면 가장 오래된 것을 거둔다
        PROPERTY( Min = 0 )
        float32 _toggleRadius{ 1.5f }; ///< 같은 종류 표식이 이 안에 있으면 새로 세우지 않고 거둔다
        PROPERTY( Min = 0 )
        float32 _reach{ 8.0f }; ///< 조준 지점이 없을 때 앞쪽으로 세우는 거리(m)
        PROPERTY( Min = 0 )
        float32 _aimDistance{ 60.0f }; ///< 카메라 광선으로 조준 지점을 찾는 거리(m)
    };

    /** @brief `PingBoard::place` 의 결과입니다. */
    ENUM()
    enum class MarkResult : uint8
    {
        Placed,
        Removed, ///< 같은 자리의 같은 종류를 거뒀다
        TooSoon, ///< 도배 제한
    };

    /** @class PingBoard @brief 한 주인의 표식 목록입니다(세운 차례). */
    class SW_GAME_API PingBoard
    {
    public:
        /** @struct Mark @brief 세워진 표식 하나입니다. */
        struct Mark
        {
            float3           _position{};
            Countdown        _remaining{};
            GameObjectHandle _target{}; ///< 따라가는 대상(적 태그). 비면 자리에 선다
            PingType         _type{ PingType::Enemy };
        };

        PingBoard();

        /** @brief 표식을 세웁니다. @p target 이 있으면 대상을 따라가며, 같은 대상의 같은 종류를 다시 세우면 거둡니다. */
        MarkResult place( PingType type, const float3& position, const MarkRules& rules, const GameObjectHandle& target = GameObjectHandle{} );
        /** @brief @p index 번째 표식의 대상 자리를 옮깁니다. 값이 없으면 대상이 사라진 것이라 표식을 거둡니다. 거뒀으면 true 입니다. */
        [[nodiscard]] bool updateTargetPosition( size_t index, const optional<float3>& position );
        /** @brief 시간을 흘립니다. 만료된 표식이 있어 목록이 바뀌었으면 true 입니다. */
        [[nodiscard]] bool advance( GameSeconds deltaTime );

        const vector<Mark>& getMarks() const { return _listMark; }

    private:
        vector<Mark> _listMark;
        Countdown    _cooldown;
    };
} // namespace sw
