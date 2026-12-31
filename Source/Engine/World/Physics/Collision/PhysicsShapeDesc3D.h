/**
 * @file PhysicsShapeDesc3D.h
 * @brief 3D 와 2D 셰이프 서술자입니다. 데이터(컴포넌트 PROPERTY, 물리 에셋)와 런타임(바디 생성)이 같은 타입을 씁니다.
 * @details 바디 하나에 셰이프가 둘 이상이면 컴파운드다(각 셰이프가 바디 기준 위치와 회전을 가진다). 차원마다 다른 것은 셰이프 종류와
 *          크기 필드뿐이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IPhysicsDebugRenderer;
    struct MeshCollisionAsset;

    /** @brief 3D 셰이프 종류입니다(Jolt 의 Box, Sphere, Capsule, ConvexHull, Mesh). 종류마다의 성질 · 형상 함수는 `PhysicsShapeDesc3D.cpp` 의 표 한 줄입니다. */
    ENUM()
    enum class PhysicsShapeType3D : uint8
    {
        Box = 0,
        Sphere,
        Capsule,      ///< 로컬 Y 축으로 선 캡슐이다. 원기둥 반 높이(`_halfHeight`)와 반지름으로 정한다.
        ConvexHull,   ///< `_listPoint`(비었으면 `_meshCollision` 의 점 전부)를 감싸는 볼록 껍질이다.
        TriangleMesh, ///< `_listPoint` 와 `_listIndex`(비었으면 `_meshCollision`)의 삼각형이다. Static 과 Kinematic 바디만 쓸 수 있다(움직이는 메시 충돌은 백엔드가 막는다).
        Count,
    };

    /** @brief 2D 셰이프 종류입니다(Box2D 의 polygon, circle, capsule, chain). */
    ENUM()
    enum class PhysicsShapeType2D : uint8
    {
        Box = 0,
        Circle,
        Capsule, ///< 로컬 Y 축으로 선 캡슐이다.
        Polygon, ///< `_listPoint` 의 볼록 다각형이다(`PhysicsShapeDesc2D::kMaxPolygonPointCount` 점까지, 넘으면 오류다. 오목하면 볼록 껍질을 쓴다).
        Chain,   ///< `_listPoint` 를 이은 선분 체인이다(지형). 한쪽 면만 막고, `_bLoop` 면 닫는다.
    };

    /**
     * @brief 3D 셰이프 하나입니다.
     * @code
     *     <PhysicsShapeDesc3D _type="Capsule" _radius="0.12" _halfHeight="0.18" _localPosition="0,0.2,0" _material="Flesh" />
     * @endcode
     */
    REFLECT()
    struct SW_API PhysicsShapeDesc3D
    {
        REFLECT_BODY();
        /** @brief 셰이프의 부피를 나눠 받는 표본 점입니다(부력의 폰툰 자리). */
        struct VolumeSamples
        {
            static constexpr uint32  kMaxCount           = 4;
            static constexpr float32 kSphereVolumeFactor = 4.0f / 3.0f * MathUtil::kPi; ///< 반지름³ 에 곱하는 구 부피 계수

            float3  _arrOffset[kMaxCount]{}; ///< 셰이프 로컬
            float32 _volume{ 0.0f };         ///< 0 이면 부피가 없는 모양이다(삼각 메시)
            uint32  _count{ 0 };
        };

        /** @brief 셰이프의 점과 삼각형을 보는 창입니다. 서술자 자신의 것이거나, 충돌 에셋에서 왔으면 그 에셋을 붙들고 가리킵니다. */
        struct Geometry
        {
            span<const float3>                   _listPoint;
            span<const uint32>                   _listIndex;
            span<const uint8>                    _cooked; ///< 에셋에서 왔을 때 이 종류 · 구간의 구운 백엔드 셰이프(`PhysicsBackend::cookShape3D`). 바디는 이것을 되살린다
            shared_ptr<const MeshCollisionAsset> _pAsset; ///< 에셋에서 왔을 때만 있다
        };

        PROPERTY( Tooltip = "Shape type" )
        PhysicsShapeType3D _type{ PhysicsShapeType3D::Box };
        PROPERTY( Tooltip = "Box half size", Units = m, Meta = "Shape=Box, ShapeSelector=_type, ShapeCenter=_localPosition, ShapeRotation=_localRotation, ShapeScale=Physics" )
        float3 _halfExtents{ 0.5f, 0.5f, 0.5f };
        PROPERTY( Min = 0.0, Tooltip = "Sphere / capsule radius", Units = m,
                  Meta = "Shape=Sphere|Capsule, ShapeSelector=_type, ShapeRange=_halfHeight, ShapeCenter=_localPosition, ShapeRotation=_localRotation, ShapeScale=Physics" )
        float32 _radius{ 0.5f };
        PROPERTY( Min = 0.0, Tooltip = "Capsule: half the length of the cylinder part along local Y", Units = m )
        float32 _halfHeight{ 0.5f };
        PROPERTY( Tooltip = "Offset from the body origin", Units = m )
        float3 _localPosition{};
        PROPERTY( Tooltip = "Rotation relative to the body (pitch, yaw, roll)", Units = rad )
        float3 _localRotation{};
        PROPERTY( Tooltip = "Convex hull points / triangle mesh vertices (body local)", Meta = "Shape=None" )
        vector<float3> _listPoint;
        PROPERTY( Tooltip = "Triangle mesh: three vertex indices per triangle" )
        vector<uint32> _listIndex;
        /** @brief 볼록 껍질 · 삼각 메시를 채울 충돌 에셋입니다(임포트 · 쿠킹이 메시에서 미리 만든다). 점을 직접 적지 않았을 때만 쓴다. 메시 로컬 좌표가 셰이프 로컬이다. */
        PROPERTY( Tooltip = "Convex hull / triangle mesh: .meshcollision asset to fill the points from when _listPoint is empty" )
        AssetRef<MeshCollisionAsset> _meshCollision;
        /** @brief 삼각 메시가 `_meshCollision` 에서 이 이름의 구간 삼각형만 씁니다(비었으면 전체). 오브젝트 여럿의 기하를 파일 하나에 담는 쿠킹 산출물(씬의 구운 길)이 쓴다. 볼록 껍질은 점 전부를 감싼다. */
        PROPERTY( Tooltip = "Triangle mesh: only this section of _meshCollision (empty: the whole mesh)" )
        hashed_string _meshSection{};
        PROPERTY( Tooltip = "Physics material name (empty: the body's material)", NameSource = PhysicsMaterial )
        hashed_string _material{};
        /** @brief 실행 중에 구운 삼각 메시 · 볼록 껍질입니다(지형 충돌 `MeshCollisionAsset::makeTriangleMesh`, 파괴 잎 `makeConvexHull`). 있으면 점 칸 · `_meshCollision` 대신 이것을 씁니다. 저장하지 않습니다. */
        shared_ptr<const MeshCollisionAsset> _pBuiltMesh{};

        /// .cpp 에 둔다 — `AssetRef<MeshCollisionAsset>` 의 칸이 만들어지는 곳만 충돌 에셋을 알면 되어(AssetRef.h 머리말) 이 헤더가 캐시 헤더 사슬을 끌어오지 않는다.
        PhysicsShapeDesc3D();

        /**
         * @brief 크기 칸으로 정해지는 도형(상자 · 구 · 캡슐)의 셰이프 로컬 경계 상자 반 크기입니다. 점으로 정해지는 모양(볼록 껍질 · 삼각 메시)은 nullopt 입니다.
         * @details 경계 상자가 필요한 쪽(스트리밍 경계 · 내비 지오메트리)이 종류를 다시 가르지 않는다. 점 모양은 부르는 쪽이 `_listPoint` 로 잰다.
         */
        [[nodiscard]] optional<float3> findPrimitiveHalfExtents() const;
        /**
         * @brief "선분 + 반지름" 인 모양(구 · 캡슐)의 선분 반 길이(로컬 Y)입니다. 구는 0, 그 밖의 모양은 nullopt 입니다.
         * @details 스프링 · 머리카락 충돌체처럼 구 · 캡슐만 받는 쪽이 씁니다.
         */
        [[nodiscard]] optional<float32> findCoreHalfLength() const;
        /** @brief 부피와 그 부피를 나눠 받는 점입니다(구는 하나, 캡슐은 위아래 둘, 상자 · 볼록 껍질은 긴 두 축으로 넷, 삼각 메시는 없음). */
        [[nodiscard]] VolumeSamples makeVolumeSamples() const;
        /**
         * @brief 점과 삼각형을 받습니다. `_pBuiltMesh` 가 있으면 그것, 아니면 점을 직접 적었거나 `_meshCollision` 이 비었을 때는 자신의 것이고, 그 밖은 충돌 에셋의 것입니다. 바디를 만드는 백엔드가 부릅니다.
         * @details 씬 미리 읽기가 에셋을 쥐고 있으면 파일을 읽지 않는다. 읽지 못했거나, 삼각 메시 · 구간을 고른 셰이프인데 삼각형이 없으면 오류를 남기고 빈 창이다.
         */
        [[nodiscard]] Geometry loadGeometry() const;
        /** @brief 셰이프 자세 @p frame 에 와이어프레임 선을 그립니다. */
        void drawWireframe( IPhysicsDebugRenderer& renderer, const RigidTransform& frame, const float4& color ) const;
        /** @brief 부피 없는 삼각형 면인가입니다. 움직이는(Dynamic) 바디와 질의 모양으로 쓰지 못하고, 기하는 `_listIndex` 의 삼각형입니다. */
        [[nodiscard]] bool isTriangleSurface() const;
        /** @brief 반지름이 세 축 배율의 최댓값을 따르는가입니다(구). 아니면 X · Z 배율을 따른다. */
        [[nodiscard]] bool hasUniformRadius() const;
        /** @brief 모든 칸의 비트가 같은가입니다(백엔드가 지은 셰이프를 나눠 쓸 조건). 수학 타입의 `==` 는 허용치 비교라 쓰지 않는다. */
        [[nodiscard]] bool isBitwiseEqual( const PhysicsShapeDesc3D& other ) const;
    };

    /** @brief 2D 셰이프 하나입니다. 2D 물리는 XY 평면이고 각은 Z 축 둘레입니다. */
    REFLECT()
    struct SW_API PhysicsShapeDesc2D
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxPolygonPointCount = 8; ///< `Polygon` 의 점 수 상한(Box2D `B2_MAX_POLYGON_VERTICES`)

        PROPERTY( Tooltip = "Shape type" )
        PhysicsShapeType2D _type{ PhysicsShapeType2D::Box };
        PROPERTY( Tooltip = "Chain: connect the last point back to the first" )
        bool _bLoop{ SW_FALSE };
        PROPERTY( Tooltip = "Box half size", Units = m, Meta = "Shape=Box, ShapeSelector=_type, ShapeCenter=_localPosition, ShapeRotation=_localAngle, ShapeScale=Physics2D" )
        float2 _halfExtents{ 0.5f, 0.5f };
        PROPERTY( Min = 0.0, Tooltip = "Circle / capsule radius", Units = m,
                  Meta = "Shape=Circle|Capsule, ShapeSelector=_type, ShapeRange=_halfHeight, ShapeCenter=_localPosition, ShapeRotation=_localAngle, ShapeScale=Physics2D" )
        float32 _radius{ 0.5f };
        PROPERTY( Min = 0.0, Tooltip = "Capsule: half the length of the straight part along local Y", Units = m )
        float32 _halfHeight{ 0.5f };
        PROPERTY( Tooltip = "Offset from the body origin", Units = m )
        float2 _localPosition{};
        PROPERTY( Tooltip = "Rotation relative to the body" )
        Radians _localAngle{};
        PROPERTY( Tooltip = "Polygon / chain points (body local)" )
        vector<float2> _listPoint;
        PROPERTY( Tooltip = "Physics material name (empty: the body's material)", NameSource = PhysicsMaterial )
        hashed_string _material{};
    };
} // namespace sw
