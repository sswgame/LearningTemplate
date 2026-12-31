/**
 * @file BallShapeWorld.h
 * @brief 해석 도형(평면 · 상자 · 캡슐 · 고리)으로 적은 경기장입니다. 코트 바닥 · 백보드 · 림 · 골대 · 담장이 이것 하나로 적힙니다.
 * @details 도형은 경기를 열 때 데이터에서 한 번 넣고 바뀌지 않는다. 열 개 안팎이라 가속 구조 없이 차례로 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `BallShapeWorld` 의 도형 종류입니다. */
    ENUM()
    enum class BallShapeType : uint8
    {
        Plane = 0,
        Box,
        Capsule,
        Ring,
        Count,
    };

    /**
     * @class BallShapeWorld
     * @brief 도형마다 면의 성질을 따로 갖는 경기장입니다.
     */
    class SW_KIT_BASE_API BallShapeWorld final : public IBallWorld
    {
    public:
        BallShapeWorld();
        ~BallShapeWorld() override;
        BallShapeWorld( const BallShapeWorld& )                = default;
        BallShapeWorld& operator=( const BallShapeWorld& )     = default;
        BallShapeWorld( BallShapeWorld&& ) noexcept            = default;
        BallShapeWorld& operator=( BallShapeWorld&& ) noexcept = default;

        /** @brief @p point 를 지나고 @p normal(단위 길이) 쪽이 열린 평면입니다. */
        void addPlane( const float3& point, const float3& normal, const BallSurfaceDef& surface );
        /** @brief 축에 나란한 상자입니다. */
        void addBox( const float3& minCorner, const float3& maxCorner, const BallSurfaceDef& surface );
        /** @brief 두 끝을 잇는 반지름 @p radius 의 기둥입니다. */
        void addCapsule( const float3& from, const float3& to, float32 radius, const BallSurfaceDef& surface );
        /** @brief 누운 고리(농구 림)입니다. @p radius 는 가운데에서 관의 가운데까지, @p halfThickness 는 관의 굵기 절반입니다. */
        void addRing( const float3& center, float32 radius, float32 halfThickness, const BallSurfaceDef& surface );
        void setWind( const float3& wind ) { _wind = wind; }

        [[nodiscard]] bool tryFindContact( const float3& position, float32 radius, BallContact& outContact ) const override;
        float3             getWind() const override { return _wind; }

    private:
        /** @brief 도형 하나입니다. 칸의 뜻은 `add…` 가 정한다. */
        struct Shape
        {
            float3         _from{};
            float3         _to{};
            BallSurfaceDef _surface{};
            float32        _radius{ 0.0f };
            float32        _halfThickness{ 0.0f };
            BallShapeType  _type{ BallShapeType::Plane };
        };

        /** @brief @p shape 의 겉에서 @p position 까지의 거리(안이면 음수)와 바깥쪽 법선입니다. */
        static float32 computeDistance( const Shape& shape, const float3& position, float3& outNormal );

    private:
        vector<Shape> _listShape;
        float3        _wind;
    };
} // namespace sw
