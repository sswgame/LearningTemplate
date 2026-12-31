/**
 * @file TeamBrain.h
 * @brief 팀 하나의 자리 나누기입니다. 공을 쫓는 한 명, 공격 대형, 상대 마크를 선수마다 할 일 하나로 냅니다.
 * @details 종목의 공 다루기(슛 · 패스 · 태클)는 모른다. 그 판단은 종목 규칙이 이 할 일을 받아 한다.
 *          난수도 상태도 없어 같은 자리에서는 늘 같은 답이다. 걸음마다가 아니라 선수가 생각하는 때에만 부른다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 선수가 지금 맡은 일입니다. */
    ENUM()
    enum class FieldOrderType : uint8
    {
        Support = 0, ///< 대형의 제 자리로 간다
        Carry,       ///< 공을 가졌다. 어디로 갈지는 종목 규칙이 정한다
        Chase,       ///< 임자 없는 공을 쫓는다(팀에 한 명)
        Mark,        ///< `_opponent` 와 골 사이를 막는다
        Count,
    };

    /** @brief 선수 한 명의 할 일입니다. */
    REFLECT()
    struct FieldOrder
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _target{}; ///< 가려는 땅 자리
        PROPERTY( Min = -1 )
        int32 _opponent{ constant::InvalidIndex::kInt32 }; ///< 맡은 상대의 팀 안 번호. 상태 바이트 칸이라 없으면 -1 이다
        PROPERTY()
        FieldOrderType _type{ FieldOrderType::Support };
    };

    /**
     * @struct TeamBrain
     * @brief 팀이 보는 지금 판과 그 판에서 할 일을 나누는 계산입니다. 목록은 팀 안 번호 순서이고 부르는 동안만 빌린다.
     */
    struct SW_KIT_BASE_API TeamBrain
    {
        vector_reference<const float3> _listTeammate{};
        vector_reference<const float3> _listOpponent{};
        vector_reference<const float3> _listSpot{};           ///< 공격 대형의 자리
        float3                         _ball{};               ///< 공을 쫓아갈 자리(떨어질 곳)
        float3                         _goal{};               ///< 우리가 막는 골
        optional<int32>                _carrier{};            ///< 공을 가진 우리 선수
        float32                        _markDistance{ 0.0f }; ///< 맡은 상대에게서 골 쪽으로 떨어지는 거리(m)
        uint8                          _bBallLoose{ SW_FALSE };
        uint8                          _bAttacking{ SW_FALSE };

        /** @brief 선수마다 할 일을 @p outListOrder(팀 안 번호 순서)에 담습니다. 자리나 상대가 모자라 남은 선수는 선 자리를 지킵니다. */
        void assignOrders( vector<FieldOrder>& outListOrder ) const;
    };
} // namespace sw
