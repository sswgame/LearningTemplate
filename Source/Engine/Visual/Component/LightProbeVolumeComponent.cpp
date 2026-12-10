#include "pch.h"

#include "Engine/Visual/Component/LightProbeVolumeComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct LightProbeVolumeComponentInternal
        {
            /// @brief 간격의 하한 — 0 이면 프로브 수가 무한이다.
            static constexpr float32 kMinSpacing{ 0.1f };
            /// @brief 복셀 상자가 볼륨 상자 바깥으로 더 가지는 고정 여유(m) — 간격에 더한다. 상자 가장자리 프로브 곁의 벽이 빠지지 않게 한다.
            static constexpr float32 kVoxelMargin{ 2.0f };
            /// @brief 상한을 넘은 격자의 간격을 올리는 한 걸음의 배율 — 1 % 씩 올려 넘지 않는 가장 작은 간격에 가깝게 멈춘다.
            static constexpr float32 kSpacingStep{ 1.01f };
            /// @brief 세 축 부피에서 한 축 길이로 돌리는 지수(세제곱근).
            static constexpr float32 kCubeRootExponent{ 1.0f / 3.0f };

            /** @brief 한 축의 프로브 수와 실제 간격입니다 — 상자 양 끝에 프로브가 놓이게 고르게 나눈다. */
            static void computeAxis( float32 extent, float32 spacing, uint32& outCount, float32& outSpacing )
            {
                const float32 safeSpacing = MathUtil::max( spacing, kMinSpacing );
                outCount                  = static_cast<uint32>( MathUtil::max( extent, 0.0f ) / safeSpacing ) + 1u;
                outSpacing                = ( outCount > 1u ) ? extent / static_cast<float32>( outCount - 1u ) : safeSpacing;
            }

            /** @brief 크기 @p extent · 간격 @p spacing 인 격자의 프로브 수입니다. 상한을 넘으면 0 이다(`LightProbeGridLayout::getProbeCount`). */
            static uint32 countProbes( const float3& extent, float32 spacing )
            {
                LightProbeGridLayout layout{};
                computeAxis( extent._x, spacing, layout._countX, layout._spacing._x );
                computeAxis( extent._y, spacing, layout._countY, layout._spacing._y );
                computeAxis( extent._z, spacing, layout._countZ, layout._spacing._z );
                return layout.getProbeCount();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    LightProbeVolumeComponent::LightProbeVolumeComponent()
        : _bRealtime{ SW_FALSE }
        , _probeData{}
        , _probeDataRevision{ 0 }
        , _pRealtimeVoxelScene{}
        , _realtimeVoxelSetGeneration{ 0 }
        , _realtimeVoxelChangeGeneration{ 0 }
        , _realtimeVoxelBounds{}
        , _realtimeVoxelCellSize{ 0.0f }
    {
    }

    void LightProbeVolumeComponent::setRealtime( bool bRealtime )
    {
        _bRealtime = bRealtime ? SW_TRUE : SW_FALSE;
        onPropertyChanged( hashed_string( "_bRealtime" ) );
    }

    AABB LightProbeVolumeComponent::computeRealtimeVoxelBounds() const
    {
        const float32 margin = MathUtil::max( _spacing, 0.0f ) + LightProbeVolumeComponentInternal::kVoxelMargin;
        const float3  center = getWorldPosition();
        const float3  half   = _extent * 0.5f + float3{ margin, margin, margin };
        return AABB{ center - half, center + half };
    }

    shared_ptr<const SceneVoxelizeInput> LightProbeVolumeComponent::findRealtimeVoxelScene( uint64& outPrimitiveSetGeneration, uint64& outMeshChangeGeneration ) const
    {
        const AABB bounds = computeRealtimeVoxelBounds();
        // 상자(볼륨을 옮기거나 키웠다) · 칸 크기가 그대로여야 캐시를 쓸 수 있다. 프리미티브 집합은 부르는 쪽이 세대로 따진다(바뀐 칸만 다시 칠한다).
        const bool bSameBounds    = _realtimeVoxelBounds._min == bounds._min && _realtimeVoxelBounds._max == bounds._max;
        const bool bUsable        = _pRealtimeVoxelScene != nullptr && bSameBounds && MathUtil::nearEqual( _realtimeVoxelCellSize, _voxelSize );
        outPrimitiveSetGeneration = _realtimeVoxelSetGeneration;
        outMeshChangeGeneration   = _realtimeVoxelChangeGeneration;
        return bUsable ? _pRealtimeVoxelScene : nullptr;
    }

    void LightProbeVolumeComponent::setRealtimeVoxelScene( shared_ptr<const SceneVoxelizeInput> scene, uint64 primitiveSetGeneration, uint64 meshChangeGeneration ) const
    {
        _pRealtimeVoxelScene           = std::move( scene );
        _realtimeVoxelSetGeneration    = primitiveSetGeneration;
        _realtimeVoxelChangeGeneration = meshChangeGeneration;
        _realtimeVoxelBounds           = computeRealtimeVoxelBounds();
        _realtimeVoxelCellSize         = _voxelSize;
    }

    bool LightProbeVolumeComponent::computeStreamingBounds( AABB& outBox ) const
    {
        const float3 center = getWorldPosition();
        outBox              = AABB{ center - _extent * 0.5f, center + _extent * 0.5f };
        return true;
    }

    void LightProbeVolumeComponent::setExtent( const float3& extent )
    {
        _extent = float3{ MathUtil::max( extent._x, 0.0f ), MathUtil::max( extent._y, 0.0f ), MathUtil::max( extent._z, 0.0f ) };
        onPropertyChanged( hashed_string( "_extent" ) );
    }

    void LightProbeVolumeComponent::setSpacing( float32 spacing )
    {
        _spacing = MathUtil::max( spacing, LightProbeVolumeComponentInternal::kMinSpacing );
        onPropertyChanged( hashed_string( "_spacing" ) );
    }

    LightProbeGridLayout LightProbeVolumeComponent::computeLayout() const
    {
        using Internal = LightProbeVolumeComponentInternal;
        LightProbeGridLayout layout{};
        Internal::computeAxis( _extent._x, _spacing, layout._countX, layout._spacing._x );
        Internal::computeAxis( _extent._y, _spacing, layout._countY, layout._spacing._y );
        Internal::computeAxis( _extent._z, _spacing, layout._countZ, layout._spacing._z );
        layout._origin = getWorldPosition() - _extent * 0.5f;
        // 축마다 1 개 이상이라 0 은 상한을 넘은 격자다. 베이크 · 실시간 갱신 · 셰이더가 모두 이 볼륨을 건너뛰므로 까닭을 남긴다(수집이 프레임마다 불러 한 번만).
        // 편집 · 읽기는 간격을 고쳐 담으므로(`fitSpacingToProbeLimit`) 여기 오는 것은 변경 알림 없이 칸을 쓴 경우뿐이다.
        if ( layout.getProbeCount() == 0 )
        {
            SW_LOG_ERROR_ONCE_ID( "LightProbeVolume.TooManyProbes", "Light probe volume: %# x %# x %# probes is over the limit %# - the volume gives no probes. Raise the spacing or shrink the extent",
                                  layout._countX, layout._countY, layout._countZ, LightProbeGridLayout::kMaxProbeCount );
        }
        return layout;
    }

    const LightProbeGrid* LightProbeVolumeComponent::findProbeData() const
    {
        if ( _probeData._listProbe.empty() )
            return nullptr;
        // 볼륨을 옮기거나 크기를 바꾸고 다시 베이크하지 않았으면 옛 격자의 빛이다 — 쓰지 않는다.
        if ( _probeData._layout.matches( computeLayout(), MathUtil::kCoarseEpsilon ) == false )
            return nullptr;
        return &_probeData;
    }

    bool LightProbeVolumeComponent::applyProbeData( LightProbeGrid&& grid, string_view path )
    {
        const expected<void> valid    = ValidationContext::validateToExpected( grid, {} );
        const bool           bMatches = valid.has_value() && grid._layout.matches( computeLayout(), MathUtil::kCoarseEpsilon );
        if ( bMatches == false )
        {
            SW_LOG_ERROR_ID( "LightProbeVolume.LightProbeDataDoes", "Light probe data for '%#' does not fit this volume (%#)", string( path ).c_str(),
                             valid.has_value() ? string_view{ "grid layout differs" } : valid.error().message() );
            return false;
        }
        _probeData     = std::move( grid );
        _probeDataPath = path;
        ++_probeDataRevision;
        return true;
    }

    void LightProbeVolumeComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        fitSpacingToProbeLimit(); // 데이터가 맞는지는 고친 격자로 본다
        reloadProbeData();
    }

    void LightProbeVolumeComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == hashed_string( "_extent" ) || propertyName == hashed_string( "_spacing" ) )
            fitSpacingToProbeLimit();
        if ( propertyName == hashed_string( "_probeDataPath" ) )
            reloadProbeData();
    }

    void LightProbeVolumeComponent::fitSpacingToProbeLimit()
    {
        using Internal = LightProbeVolumeComponentInternal;
        if ( Internal::countProbes( _extent, _spacing ) > 0 )
            return;
        // 축마다 floor(크기 / 간격) + 1 ≥ 크기 / 간격 이라 세제곱근 값이 하한이다. 거기서 1 % 씩 올리면 몇 번 안에 맞는다(간격이 가장 긴 축을 넘으면 축마다 1 개다).
        const float32 lowerBound = MathUtil::pow( _extent._x * _extent._y * _extent._z / static_cast<float32>( LightProbeGridLayout::kMaxProbeCount ), Internal::kCubeRootExponent );
        float32       spacing    = MathUtil::max( MathUtil::max( _spacing, Internal::kMinSpacing ), lowerBound );
        while ( Internal::countProbes( _extent, spacing ) == 0 )
        {
            spacing *= Internal::kSpacingStep;
        }
        SW_LOG_WARNING_ID( "LightProbeVolume.SpacingRaised", "Light probe volume: spacing %# m is over the %# probe limit for extent (%#, %#, %#) - raised to %# m", _spacing,
                           LightProbeGridLayout::kMaxProbeCount, _extent._x, _extent._y, _extent._z, spacing );
        _spacing = spacing;
    }

    void LightProbeVolumeComponent::reloadProbeData()
    {
        // 아래의 읽기 · 비우기가 모두 데이터를 바꾼다 — 갈래마다 올리지 않고 들어올 때 한 번 올린다.
        ++_probeDataRevision;
        _probeData.clear();
        if ( _probeDataPath.empty() )
            return;
        const expected<void> loaded = _probeData.loadFromAsset( _probeDataPath.id() );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LightProbeVolume.LightProbeDataCould", "Light probe data '%#' could not be loaded (%#) - the volume gives no indirect light until it is baked again", _probeDataPath.c_str(),
                             loaded.error().message() );
            return;
        }
        if ( _probeData._layout.matches( computeLayout(), MathUtil::kCoarseEpsilon ) == false )
            SW_LOG_ERROR_ID( "LightProbeVolume.LightProbeDataBaked", "Light probe data '%#' was baked for a different volume layout - bake the volume again", _probeDataPath.c_str() );
    }
} // namespace sw
