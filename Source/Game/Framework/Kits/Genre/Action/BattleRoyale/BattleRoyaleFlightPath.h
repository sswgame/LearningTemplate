/**
 * @file BattleRoyaleFlightPath.h
 * @brief 비행기 경로입니다. 맵을 가로지르는 시드 기반 무작위 직선이며 뛰어내릴 수 있는 구간이 있습니다. 뛰어내린 뒤의 낙하는 공용 `SkydiveBody` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BattleRoyaleFlightDef;

    /**
     * @struct BattleRoyaleFlightPath
     * @brief 비행기 한 번의 경로입니다. 맵은 [0, mapSize]² 이고, 경로는 한 변에서 들어와 다른 변으로 나갑니다.
     */
    REFLECT( DevReflect )
    struct SW_KIT_API BattleRoyaleFlightPath
    {
        REFLECT_BODY( DevReflect );
        float2  _start{};
        float2  _end{};
        float32 _speed{ 100.0f };
        float32 _altitude{ 600.0f };
        float32 _jumpStartRatio{ 0.0f };
        float32 _jumpEndRatio{ 1.0f };

        /**
         * @brief 시드로 방향과 중심에서 비킨 거리를 골라 맵 경계에서 자른 경로를 @p outPath 에 담습니다. 같은 시드면 같은 경로가 나옵니다.
         * @return 비행 설정이 `PROPERTY( Min · Max )` 범위 안이고 @p mapSize 가 1 이상이면 true 입니다. 밖이면 오류를 남기고 false 이며 @p outPath 를 바꾸지 않습니다(값을 조용히 맞추지 않는다).
         */
        [[nodiscard]] static bool tryMakeRandom( const BattleRoyaleFlightDef& settings, float32 mapSize, uint32 seed, BattleRoyaleFlightPath& outPath );

        /** @brief 이륙 뒤 @p time 초의 비행기 수평 위치를 반환합니다. 경로가 끝난 뒤에는 끝 위치를 반환합니다. */
        float2 computePosition( float32 time ) const;
        /** @brief 그 시각에 뛰어내릴 수 있는지 반환합니다. */
        bool    canJump( float32 time ) const;
        float32 computeJumpOpenTime() const { return computeDuration().toSecondsFloat32() * _jumpStartRatio; }
        /** @brief 이 시각에 아직 비행기에 탄 사람은 모두 내립니다. */
        float32 computeJumpCloseTime() const { return computeDuration().toSecondsFloat32() * _jumpEndRatio; }

    private:
        FUNCTION( TestCallable )
        float32 computeLength() const;
        FUNCTION( TestCallable )
        Duration computeDuration() const;
    };
} // namespace sw
