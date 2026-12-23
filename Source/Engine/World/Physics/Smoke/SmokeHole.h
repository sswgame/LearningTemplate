/**
 * @file SmokeHole.h
 * @brief 연막을 걷어 내는 구멍의 모양과 수명입니다.
 * @details 내는 쪽(광선 사격 · 근접 · 폭발 · 차량)은 이 층만 보고, 연막 구름(`World/Environment/Fog`)이 읽는다 — 바람처럼 매체를 미는 값이라 물리 층에 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct SmokeHole
     * @brief 연막을 걷어 낸 구멍 하나입니다 — 선분을 감싼 캡슐(구는 두 끝이 같다). 잠시 다 걷혔다가 서서히 다시 찬다.
     * @details 만드는 길은 아래 네 가지다(탄도는 가는 원통, 폭발은 구, 휘두름, 차량의 뒤끌림) — 크기와 시간은 여기 한 곳이 정한다.
     */
    REFLECT()
    struct SW_API SmokeHole
    {
        REFLECT_BODY();

        /** @brief 구멍 가장자리에서 걷힘이 0 → 1 로 서는 폭(반경에 대한 비율)입니다. volumetric_fog.hlsl 의 `kSmokeHoleSoftness` 와 같다. */
        static constexpr float32 kEdgeSoftness = 0.5f;
        // shortcut: 탄도 원통은 froxel 한 칸(10 m 에서 약 0.15 m)보다 얇으면 화면에서 사라져 0.3 m 로 둔다. 볼륨 해상도를 올리면 줄인다.
        static constexpr float32 kTracerRadius = 0.3f;
        static constexpr float32 kSweepRadius  = 0.6f;

        PROPERTY()
        float3 _start{};
        PROPERTY()
        float3 _end{};
        PROPERTY( Units = m )
        float32 _radius{ 0.0f };
        PROPERTY( Units = s )
        float32 _age{ 0.0f };
        PROPERTY( Units = s )
        float32 _holdTime{ 0.0f };
        PROPERTY( Units = s )
        float32 _refillTime{ 1.0f };

        static SmokeHole makeTracer( const float3& start, const float3& end );
        static SmokeHole makeBlast( const float3& center, float32 radius );
        static SmokeHole makeSweep( const float3& start, const float3& end );
        static SmokeHole makeWake( const float3& start, const float3& end, float32 radius );
        /** @brief 선언 순서의 칸을 차례로 견준 순서입니다. 여러 스레드가 낸 구멍의 차례를 낸 때가 아니라 값으로 정할 때 씁니다. */
        static bool isOrderedBefore( const SmokeHole& lhs, const SmokeHole& rhs );

        /** @brief 지금 걷는 세기(1 = 다 걷힘, 0 = 다시 참)입니다. */
        float32 computeStrength() const;
        bool    isExpired() const { return _age >= _holdTime + _refillTime; }
        /** @brief @p position 에서 걷힌 비율(0..1)입니다. */
        float32 computeClearance( const float3& position ) const;
    };

    /** @brief 그리기에 올리는 구멍 하나입니다(값 타입 — 게임 스레드가 패킷에 싣는다). */
    struct SmokeHoleDrawData
    {
        float3  _start{};
        float32 _radius{ 0.0f };
        float3  _end{};
        float32 _strength{ 0.0f };
    };
} // namespace sw
