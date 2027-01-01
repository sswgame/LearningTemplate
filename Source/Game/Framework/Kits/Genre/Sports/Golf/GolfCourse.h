/**
 * @file GolfCourse.h
 * @brief 골프 홀 하나의 땅입니다. 언덕을 더한 높이, 자리마다의 지면 종류, 바람, 구멍과 벌타 자리를 답합니다.
 * @details 해석 도형 경기장(`BallShapeWorld`)은 굽은 땅과 자리마다 다른 면을 적지 못해 `IBallWorld` 를 따로 구현한다.
 *          날려 보는 공과 진짜 공이 같은 `advanceBall` 을 타므로 예측이 실제와 갈라지지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GolfCatalog;
    struct GolfGroundDef;
    struct GolfHoleDef;

    /** @brief 공을 한 걸음 움직인 뒤의 처지입니다. */
    ENUM()
    enum class GolfBallResult : uint8
    {
        Moving = 0,
        Rest,
        InHole,
        Penalty, ///< 벌타 지면이나 경계 밖에 닿았다
    };

    /**
     * @class GolfCourse
     * @brief 홀 하나입니다. 카탈로그를 빌려 쓰므로 카탈로그보다 오래 살지 않아야 합니다.
     */
    class SW_KIT_API GolfCourse final : public IBallWorld
    {
    public:
        GolfCourse();

        void initialize( const GolfCatalog& catalog, const GolfHoleDef& hole, const float3& wind );

        [[nodiscard]] bool tryFindContact( const float3& position, float32 radius, BallContact& outContact ) const override;
        float3             getWind() const override { return _wind; }

        /** @brief 땅 자리(XZ) @p position 의 높이입니다. */
        float32 computeHeight( const float3& position ) const;
        /** @brief 땅 자리(XZ) @p position 의 지면 종류입니다. */
        const GolfGroundDef& getGround( const float3& position ) const;
        /** @brief 공이 @p position 의 땅에 닿으면 받는 벌타입니다. 칠 수 있는 곳이면 0 입니다. */
        int32 computePenalty( const float3& position ) const;
        /** @brief 땅 자리 @p spot 에 놓인 공의 가운데입니다. */
        float3 computeBallPosition( const float2& spot ) const;
        /** @brief 구멍의 땅 자리(높이 포함)입니다. */
        const float3& getPin() const { return _pin; }
        /** @brief 공을 한 걸음 움직이고 멈춤 · 홀 인 · 벌타를 가립니다. */
        [[nodiscard]] GolfBallResult advanceBall( BallState& inoutBall, StepSeconds stepTime ) const;

    private:
        /** @brief 높이와 함께 옆 · 앞뒤 기울기를 냅니다. */
        float32 computeHeight( const float3& position, float2& outSlope ) const;

    private:
        const GolfCatalog*           _pCatalog; ///< 빌린 규칙. `initialize` 뒤에는 늘 있다
        const GolfHoleDef*           _pHole;    ///< `_pCatalog` 안의 홀 줄
        const GolfGroundDef*         _pBaseGround;
        vector<const GolfGroundDef*> _listZoneGround; ///< 구역 순서. 닿을 때마다 이름으로 찾지 않게 미리 찾는다
        float3                       _wind;
        float3                       _pin;
    };
} // namespace sw
