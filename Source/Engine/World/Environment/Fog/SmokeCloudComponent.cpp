#include "pch.h"

#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    namespace
    {
        struct SmokeCloudInternal
        {
            static constexpr float32 kUnitRadius    = 0.5f;                   ///< 상자 공간(-0.5..0.5)에 내접한 타원체의 반지름
            static constexpr float32 kStartSize     = 0.2f;                   ///< 피기 시작할 때의 크기(다 핀 것의 비율)
            static constexpr float32 kEdgeSoftness  = SW_SMOKE_EDGE_SOFTNESS; ///< 타원체 가장자리의 옅어지는 폭(volumetric_fog.hlsl 과 같은 정의)
            static constexpr float32 kSampleStep    = 0.25f;                  ///< 시선 적분 걸음(m)
            static constexpr int32   kMaxSampleStep = 128;

            static float3 transformPoint( const float3& point, const float4x4& matrix )
            {
                const float4 result = float4::transform( float4{ point._x, point._y, point._z, 1.0f }, matrix );
                return float3{ result._x, result._y, result._z };
            }
        };
    } // namespace

    SmokeCloudComponent::SmokeCloudComponent( GameObject& owner )
        : LocalFogVolumeComponent{ owner }
    {
    }

    void SmokeCloudComponent::setTiming( float32 fuseTime, float32 growTime, float32 lifeTime, float32 fadeTime )
    {
        _fuseTime = fuseTime;
        _growTime = growTime;
        _lifeTime = lifeTime;
        _fadeTime = fadeTime;
    }

    float32 SmokeCloudComponent::computeSizeScale() const
    {
        const float32 grown = _growTime > 0.0f ? MathUtil::saturate( ( _age - _fuseTime ) / _growTime ) : 1.0f;
        // 처음에 빨리 부풀고 끝에서 느려진다.
        return SmokeCloudInternal::kStartSize + ( 1.0f - SmokeCloudInternal::kStartSize ) * grown * ( 2.0f - grown );
    }

    float32 SmokeCloudComponent::computeDensityScale() const
    {
        if ( _age < _fuseTime )
            return 0.0f;
        if ( _lifeTime <= 0.0f )
            return 1.0f;
        const float32 remaining = _fuseTime + _lifeTime - _age;
        if ( _fadeTime <= 0.0f )
            return remaining > 0.0f ? 1.0f : 0.0f;
        return MathUtil::saturate( remaining / _fadeTime );
    }

    void SmokeCloudComponent::writeDrawData( LocalFogVolumeDrawData& outData ) const
    {
        LocalFogVolumeComponent::writeDrawData( outData );
        const float32 size  = computeSizeScale();
        float4x4&     world = outData._world;
        world._11 *= size;
        world._12 *= size;
        world._13 *= size;
        world._21 *= size;
        world._22 *= size;
        world._23 *= size;
        world._31 *= size;
        world._32 *= size;
        world._33 *= size;
        world._41 += _drift._x;
        world._42 += _drift._y;
        world._43 += _drift._z;
        outData._worldToLocal = world.inverse();
        outData._height *= size;
        outData._heightFalloff = 0.0f; // 연막은 높이 감쇠 없이 타원체 가장자리만 옅다
        outData._density *= computeDensityScale();
        outData._bSmoke = SW_TRUE;
    }

    void SmokeCloudComponent::advance( float32 deltaTime, const float3& windVelocity )
    {
        _age += deltaTime;
        if ( _age > _fuseTime )
            _drift = _drift + windVelocity * ( _windDrift * deltaTime );

        uint32 keepCount = 0;
        for ( uint32 index = 0; index < static_cast<uint32>( _listHole.size() ); ++index )
        {
            SmokeHole hole = _listHole[index];
            hole._age += deltaTime;
            if ( hole.isExpired() == false )
                _listHole[keepCount++] = hole;
        }
        _listHole.resize( keepCount );
    }

    void SmokeCloudComponent::addHole( const SmokeHole& hole )
    {
        // 자라는 중에 낸 구멍도 남게 다 핀 크기의 경계로 본다.
        LocalFogVolumeDrawData full{};
        LocalFogVolumeComponent::writeDrawData( full );
        const float4x4& world = full._world;
        const float3    center{ world._41 + _drift._x, world._42 + _drift._y, world._43 + _drift._z };
        const float32   axisX = float3{ world._11, world._12, world._13 }.getLength();
        const float32   axisY = float3{ world._21, world._22, world._23 }.getLength();
        const float32   axisZ = float3{ world._31, world._32, world._33 }.getLength();
        const float32   reach = SmokeCloudInternal::kUnitRadius * MathUtil::max( axisX, MathUtil::max( axisY, axisZ ) ) + hole._radius;
        if ( float3::getDistanceSquaredToSegment( center, hole._start, hole._end ) > reach * reach )
            return;

        if ( _listHole.size() >= kMaxHoleCount )
            _listHole.erase( _listHole.begin() );
        _listHole.push_back( hole );
    }

    float32 SmokeCloudComponent::computeDepth( const float3& from, const float3& to ) const
    {
        LocalFogVolumeDrawData data{};
        writeDrawData( data );
        if ( data._density <= 0.0f )
            return 0.0f;

        // 상자 공간의 반지름 0.5 구가 타원체다. 변환이 아핀이라 선분은 선분으로 남는다.
        const float3  localFrom = SmokeCloudInternal::transformPoint( from, data._worldToLocal );
        const float3  localAxis = SmokeCloudInternal::transformPoint( to, data._worldToLocal ) - localFrom;
        const float32 a         = localAxis._x * localAxis._x + localAxis._y * localAxis._y + localAxis._z * localAxis._z;
        const float32 b         = localFrom._x * localAxis._x + localFrom._y * localAxis._y + localFrom._z * localAxis._z;
        const float32 c         = localFrom._x * localFrom._x + localFrom._y * localFrom._y + localFrom._z * localFrom._z - SmokeCloudInternal::kUnitRadius * SmokeCloudInternal::kUnitRadius;
        const float32 disc      = b * b - a * c;
        if ( a <= 0.0f || disc <= 0.0f )
            return 0.0f;
        const float32 root  = MathUtil::sqrt( disc );
        const float32 enter = MathUtil::max( ( -b - root ) / a, 0.0f );
        const float32 leave = MathUtil::min( ( -b + root ) / a, 1.0f );
        if ( leave <= enter )
            return 0.0f;

        const float32 length = ( to - from ).getLength() * ( leave - enter );
        const int32   count  = MathUtil::clamp( static_cast<int32>( length / SmokeCloudInternal::kSampleStep ) + 1, 1, SmokeCloudInternal::kMaxSampleStep );
        float32       depth  = 0.0f;
        for ( int32 index = 0; index < count; ++index )
        {
            const float32 t         = enter + ( leave - enter ) * ( static_cast<float32>( index ) + 0.5f ) / static_cast<float32>( count );
            const float32 radius    = ( localFrom + localAxis * t ).getLength() * 2.0f;
            const float32 edge      = MathUtil::saturate( ( 1.0f - radius ) / SmokeCloudInternal::kEdgeSoftness );
            const float3  position  = from + ( to - from ) * t;
            float32       clearance = 0.0f;
            for ( const SmokeHole& hole : _listHole )
            {
                clearance = MathUtil::max( clearance, hole.computeClearance( position ) );
            }
            depth += edge * ( 1.0f - clearance );
        }
        return depth * data._density * length / static_cast<float32>( count );
    }

    float32 SmokeCloudComponent::computeTransmittance( const GameObjectManager& manager, const float3& from, const float3& to )
    {
        float32 depth = 0.0f;
        for ( const SmokeCloudComponent* pCloud : manager.getComponentRegistry().getAll<SmokeCloudComponent>() )
        {
            if ( pCloud != nullptr && pCloud->isActiveInHierarchy() )
                depth += pCloud->computeDepth( from, to );
        }
        return depth > 0.0f ? MathUtil::exp( -depth ) : 1.0f;
    }
} // namespace sw
