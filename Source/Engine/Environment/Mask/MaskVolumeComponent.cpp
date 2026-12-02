#include "pch.h"

#include "Engine/Environment/Mask/MaskVolumeComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    namespace
    {
        struct MaskVolumeComponentInternal
        {
            /** @brief 셰이더(mask_volume.hlsli MaskVolume::isMasked)와 같은 판정입니다. 단위 모양 안(경계 포함)이면 true 다. */
            static bool isInsideUnitShape( const float4 ( &arrRow )[3], bool bSphere, const float3& worldPosition )
            {
                auto toUnit = [&worldPosition]( const float4& row )
                { return row._x * worldPosition._x + row._y * worldPosition._y + row._z * worldPosition._z + row._w; };
                const float3 unit{ toUnit( arrRow[0] ), toUnit( arrRow[1] ), toUnit( arrRow[2] ) };
                if ( bSphere )
                    return unit.getLengthSquared() <= 1.0f;
                return MathUtil::abs( unit._x ) <= 1.0f && MathUtil::abs( unit._y ) <= 1.0f && MathUtil::abs( unit._z ) <= 1.0f;
            }
        };
    } // namespace

    bool MaskVolumeComponent::computeUnitRows( float4 ( &outArrRow )[3] ) const
    {
        if ( _volume._kind == VolumeShapeKind::Unbound )
        {
            outArrRow[0] = float4{};
            outArrRow[1] = float4{};
            outArrRow[2] = float4{};
            return true;
        }
        const float3   half  = _volume._kind == VolumeShapeKind::Box ? _volume._halfExtents : float3{ _volume._radius, _volume._radius, _volume._radius };
        const float4x4 world = getWorldMatrix();
        if ( half._x <= 0.0f || half._y <= 0.0f || half._z <= 0.0f || world.determinant() == 0.0f )
            return false;
        // 행 벡터 규약이라 월드 → 로컬 → 단위 모양은 역행렬 뒤에 배율을 곱한다. 셰이더는 열을 행으로 받아 dot 하나로 축 하나를 구한다.
        const float4x4 unit = world.invert() * float4x4::makeScale( 1.0f / half._x, 1.0f / half._y, 1.0f / half._z );
        outArrRow[0]        = float4{ unit._11, unit._21, unit._31, unit._41 };
        outArrRow[1]        = float4{ unit._12, unit._22, unit._32, unit._42 };
        outArrRow[2]        = float4{ unit._13, unit._23, unit._33, unit._43 };
        return true;
    }

    bool MaskVolumeComponent::containsPoint( const float3& worldPosition ) const
    {
        float4 arrRow[3];
        if ( computeUnitRows( arrRow ) == false )
            return false;
        return MaskVolumeComponentInternal::isInsideUnitShape( arrRow, _volume._kind == VolumeShapeKind::Sphere, worldPosition );
    }

    bool MaskVolumeComponent::writeGPUElement( GPULight& outElement ) const
    {
        float4 arrRow[3];
        if ( computeUnitRows( arrRow ) == false )
            return false;
        const uint32 shape         = _volume._kind == VolumeShapeKind::Sphere ? SW_MASK_SHAPE_SPHERE : SW_MASK_SHAPE_BOX; // 무한 모양은 0 행 상자다(어디서나 원점)
        outElement._positionRadius = arrRow[0];
        outElement._colorIntensity = arrRow[1];
        outElement._directionType  = float4{};
        outElement._params         = arrRow[2];
        outElement._extra          = float4{ static_cast<float32>( shape ), static_cast<float32>( static_cast<uint32>( _channels ) ), 0.0f, 0.0f };
        return true;
    }

    MaskChannel MaskVolumeComponent::findChannelsAt( const GameObjectManager& manager, const float3& worldPosition )
    {
        MaskChannel channels = MaskChannel::None;
        for ( const MaskVolumeComponent* pVolume : manager.getComponentRegistry().getAll<MaskVolumeComponent>() )
        {
            const bool bSkip = pVolume == nullptr || pVolume->isActive() == false || pVolume->isPendingDestroy() || pVolume->_channels == MaskChannel::None;
            if ( bSkip == false && pVolume->containsPoint( worldPosition ) )
                channels |= pVolume->_channels;
        }
        return channels;
    }

    void MaskVolumeComponent::collectGPUElements( const GameObjectManager& manager, vector<GPULight>& outList )
    {
        outList.clear();
        for ( const MaskVolumeComponent* pVolume : manager.getComponentRegistry().getAll<MaskVolumeComponent>() )
        {
            if ( pVolume == nullptr || pVolume->isActive() == false || pVolume->isPendingDestroy() || pVolume->_channels == MaskChannel::None )
                continue;
            if ( outList.size() >= SW_MAX_FRAME_MASK_VOLUME )
            {
                SW_LOG_WARNING_ONCE_ID( "MaskVolumeComponent.FrameLimit", "More than %# mask volumes are active - the rest do not mask anything this frame (SW_MAX_FRAME_MASK_VOLUME)", SW_MAX_FRAME_MASK_VOLUME );
                return;
            }
            GPULight element{};
            if ( pVolume->writeGPUElement( element ) )
                outList.push_back( element );
        }
    }
} // namespace sw
