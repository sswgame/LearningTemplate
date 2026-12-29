/**
 * @file VolumeShape.h
 * @brief 볼륨 컴포넌트가 함께 쓰는 모양 값(종류 · 반 크기 · 반지름)과 그 기하 질의(밖으로 나간 거리, 경계 블렌드 무게, 가장 가까운 점, 덮는 상자)입니다.
 * @details 언리얼 AVolume 의 브러시, 유니티 Volume 의 collider 자리다. 블렌드 반경은 두 엔진 모두 모양이 아니라 볼륨이 들므로(Blend Radius · blendDistance)
 *          여기서는 인자로 받는다. 모양은 컴포넌트 월드 위치가 가운데인 축 정렬이다(회전 · 배율을 따르지 않는다).
 *          카메라 · 리스너마다 프레임마다 묻는 경로(`BlendVolumeComponent::blendAt`)라 질의는 헤더 인라인이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 볼륨 모양의 종류입니다. */
    ENUM()
    enum class VolumeShapeType : uint8
    {
        Box = 0, ///< 축 정렬 상자(반 크기)
        Sphere,  ///< 구(반지름, 0 이면 점)
        Unbound, ///< 어디서나(언리얼 bUnbound · 유니티 Global)
    };

    /**
     * @struct VolumeBox
     * @brief 축 정렬 상자만 받는 볼륨 칸입니다. 격자 · 시차 보정이 상자 식이라 구 · 무한을 받을 수 없는 탐침 컴포넌트(`LightProbeVolumeComponent` · `ReflectionProbeComponent`)가 든다.
     * @details 종류 칸이 없어 구 · 무한은 코드로 지을 수 없고 데이터(`<_volume _halfExtents="4,3,4" />`)에 `_type` 를 적으면 모르는 속성으로 읽혀 보고된다(종류를 둔 채 실행에서 건너뛰던 것을 형식으로 바꿨다).
     */
    REFLECT( DisplayName = "Volume Box", Tooltip = "Axis-aligned box volume centred on the component" )
    struct SW_API VolumeBox
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Half Extents", Tooltip = "Box half size", Units = m, Meta = "Shape=Box, ShapeAxes=World" )
        float3 _halfExtents{ 5.0f, 5.0f, 5.0f };

        /** @brief 음수 축을 0 으로 자른 반 크기입니다. 상자를 짓는 길(`make` · `VolumeShape::makeBox`)이 이 한 곳으로 자른다. */
        static float3 clampHalfExtents( const float3& halfExtents )
        {
            return float3{ MathUtil::max( halfExtents._x, 0.0f ), MathUtil::max( halfExtents._y, 0.0f ), MathUtil::max( halfExtents._z, 0.0f ) };
        }
        /** @brief 반 크기 @p halfExtents 의 상자입니다. 음수 축은 0 으로 자른다. */
        static VolumeBox make( const float3& halfExtents )
        {
            VolumeBox box;
            box._halfExtents = clampHalfExtents( halfExtents );
            return box;
        }
        /** @brief 가운데 @p center 의 상자를 @p margin 만큼 넓혀 덮는 월드 상자입니다. */
        [[nodiscard]] AABB computeBounds( const float3& center, float32 margin ) const { return AABB::fromCenterHalfSize( center, _halfExtents + float3{ margin, margin, margin } ); }
    };

    /**
     * @struct VolumeShape
     * @brief 볼륨 모양 하나입니다(파일 머리말 참고). 질의는 모두 가운데에서 잰 오프셋 @p offset(= 자리 - 컴포넌트 월드 위치)을 받는다.
     * @code
     *     <_volume _type="Box" _halfExtents="4,3,4" _radius="4" />
     * @endcode
     */
    REFLECT( DisplayName = "Volume Shape", Tooltip = "Box, sphere or unbound volume centred on the component" )
    struct SW_API VolumeShape
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Shape", Tooltip = "Box, Sphere (radius 0 is a point) or Unbound (everywhere)" )
        VolumeShapeType _type{ VolumeShapeType::Box };
        PROPERTY( DisplayName = "Half Extents", Tooltip = "Box half size", Units = m, EditCondition = "_type == Box", Meta = "Shape=Box, ShapeSelector=_type, ShapeAxes=World" )
        float3 _halfExtents{ 5.0f, 5.0f, 5.0f };
        PROPERTY( DisplayName = "Radius", Min = 0.0, Tooltip = "Sphere radius", Units = m, EditCondition = "_type == Sphere", Meta = "Shape=Sphere, ShapeSelector=_type, ShapeAxes=World" )
        float32 _radius{ 5.0f };

        /** @brief 반 크기 @p halfExtents 의 상자입니다. 음수 축은 0 으로 자른다. */
        static VolumeShape makeBox( const float3& halfExtents )
        {
            VolumeShape shape;
            shape._type        = VolumeShapeType::Box;
            shape._halfExtents = VolumeBox::clampHalfExtents( halfExtents );
            return shape;
        }
        /** @brief 반지름 @p radius 의 구입니다(0 이면 점). 음수는 0 으로 자른다. */
        static VolumeShape makeSphere( float32 radius )
        {
            VolumeShape shape;
            shape._type   = VolumeShapeType::Sphere;
            shape._radius = MathUtil::max( radius, 0.0f );
            return shape;
        }
        /** @brief 어디서나인 모양입니다. */
        static VolumeShape makeUnbound()
        {
            VolumeShape shape;
            shape._type = VolumeShapeType::Unbound;
            return shape;
        }

        /**
         * @brief 경계 블렌드 무게(0..1)입니다. 모양 안(경계 포함) 1, 밖으로 @p blendDistance 동안 1 → 0, 그 밖 0 이다.
         * @details 언리얼 Post Process Volume 의 Blend Radius, 유니티 Volume 의 blendDistance 와 같은 규칙이다(둘 다 모양 밖으로 잰다).
         */
        [[nodiscard]] float32 computeBlendWeight( const float3& offset, float32 blendDistance ) const
        {
            const float32 outside = computeOutsideDistance( offset );
            if ( outside <= 0.0f )
                return 1.0f;
            if ( outside >= blendDistance )
                return 0.0f;
            return 1.0f - outside / blendDistance;
        }
        /** @brief 모양 안에서 @p offset 에 가장 가까운 점의 오프셋입니다. 안이면 @p offset 그대로다(영역 앰비언트가 리스너 쪽 가장자리에서 소리 내는 자리). */
        [[nodiscard]] float3 computeClosestOffset( const float3& offset ) const
        {
            switch ( _type )
            {
                case VolumeShapeType::Box:
                {
                    return float3{ MathUtil::clamp( offset._x, -_halfExtents._x, _halfExtents._x ), MathUtil::clamp( offset._y, -_halfExtents._y, _halfExtents._y ),
                                   MathUtil::clamp( offset._z, -_halfExtents._z, _halfExtents._z ) };
                }
                case VolumeShapeType::Sphere:
                {
                    const float32 distance = offset.getLength();
                    if ( distance <= _radius )
                        return offset;
                    return offset * ( _radius / distance );
                }
                case VolumeShapeType::Unbound:
                {
                    return offset;
                }
            }
            return offset;
        }
        /** @brief 가운데 @p center 의 모양을 @p margin(블렌드 반경)만큼 넓혀 덮는 월드 상자입니다. 무한 모양은 덮는 자리가 없어 false 입니다(셀 나누기 · 스트리밍). */
        [[nodiscard]] bool tryComputeBounds( const float3& center, float32 margin, AABB& outBox ) const
        {
            if ( _type == VolumeShapeType::Unbound )
                return false;
            const float3 half = ( _type == VolumeShapeType::Box ? _halfExtents : float3{ _radius, _radius, _radius } ) + float3{ margin, margin, margin };
            outBox            = AABB::fromCenterHalfSize( center, half );
            return true;
        }

    private:
        /** @brief 모양 밖으로 나간 거리(m)입니다. 안이면 0 이다. 상자는 축마다 밖으로 나간 양의 길이다(모서리 밖은 모서리까지의 거리). */
        [[nodiscard]] float32 computeOutsideDistance( const float3& offset ) const
        {
            switch ( _type )
            {
                case VolumeShapeType::Box:
                {
                    const float3 excess{ MathUtil::max( MathUtil::abs( offset._x ) - _halfExtents._x, 0.0f ), MathUtil::max( MathUtil::abs( offset._y ) - _halfExtents._y, 0.0f ),
                                         MathUtil::max( MathUtil::abs( offset._z ) - _halfExtents._z, 0.0f ) };
                    return excess.getLength();
                }
                case VolumeShapeType::Sphere:
                {
                    return MathUtil::max( offset.getLength() - _radius, 0.0f );
                }
                case VolumeShapeType::Unbound:
                {
                    return 0.0f;
                }
            }
            return 0.0f;
        }
    };

    /**
     * @struct PlacedVolumeShape
     * @brief 월드에 놓인 상자 · 구입니다. 월드 위치를 단위 모양(상자 [-1, 1]³, 단위 구)으로 옮기는 행 셋이다(unit.i = dot( 행 i, ( 위치, 1 ) )).
     * @details 마스크 볼륨의 게임 질의 · 셰이더(mask_volume.hlsli MaskVolume::isMasked) · 배치 거르기(`PlacementScatter`)가 같은 판정을 읽는다.
     *          0 인 행의 축으로는 끝이 없다. 무한 모양은 세 행이 다 0 이고, 수직 기둥은 y 행이 0 이다.
     */
    struct PlacedVolumeShape
    {
        float4 _arrRow[3]{};
        uint8  _bSphere{ SW_FALSE };

        /**
         * @brief 틀 @p frameToWorld(행 벡터 규약, 틀 로컬 → 월드) 안의 로컬 점으로 같은 모양을 묻는 모양입니다.
         * @details 부모 씬 컴포넌트 기준 좌표로 배치를 계산하는 쪽(소품 흩뿌리기)이 월드 볼륨을 제 좌표로 옮겨 쓴다. unit = 행 · (로컬 · 틀) 을 행 하나로 접는다.
         */
        [[nodiscard]] PlacedVolumeShape toFrameSpace( const float4x4& frameToWorld ) const
        {
            PlacedVolumeShape shape;
            shape._bSphere = _bSphere;
            for ( int32 rowIndex = 0; rowIndex < 3; ++rowIndex )
            {
                const float4& row          = _arrRow[rowIndex];
                shape._arrRow[rowIndex]._x = row._x * frameToWorld._11 + row._y * frameToWorld._12 + row._z * frameToWorld._13;
                shape._arrRow[rowIndex]._y = row._x * frameToWorld._21 + row._y * frameToWorld._22 + row._z * frameToWorld._23;
                shape._arrRow[rowIndex]._z = row._x * frameToWorld._31 + row._y * frameToWorld._32 + row._z * frameToWorld._33;
                shape._arrRow[rowIndex]._w = row._x * frameToWorld._41 + row._y * frameToWorld._42 + row._z * frameToWorld._43 + row._w;
            }
            return shape;
        }
        /** @brief 월드 점 @p worldPosition 이 모양 안(경계 포함)이면 true 입니다. */
        [[nodiscard]] bool contains( const float3& worldPosition ) const
        {
            auto toUnit = [&worldPosition]( const float4& row )
            { return row._x * worldPosition._x + row._y * worldPosition._y + row._z * worldPosition._z + row._w; };
            const float3 unit{ toUnit( _arrRow[0] ), toUnit( _arrRow[1] ), toUnit( _arrRow[2] ) };
            if ( _bSphere == SW_TRUE )
                return unit.getLengthSquared() <= 1.0f;
            return MathUtil::abs( unit._x ) <= 1.0f && MathUtil::abs( unit._y ) <= 1.0f && MathUtil::abs( unit._z ) <= 1.0f;
        }
    };
} // namespace sw
