#include "pch.h"

#include "Engine/Visual/Component/ReflectionProbeComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    ReflectionProbeComponent::ReflectionProbeComponent()
        : _volume{ VolumeShape::makeBox( float3{ 5.0f, 2.0f, 5.0f } ) }
        , _probeData{}
    {
    }

    bool ReflectionProbeComponent::computeStreamingBounds( AABB& outBox ) const
    {
        return _volume.computeBounds( getWorldPosition(), 0.0f, outBox );
    }

    float3 ReflectionProbeComponent::computeLocalCapturePosition( const ReflectionProbeAsset& data ) const
    {
        const GameObjectManager* pManager = findManager();
        return pManager != nullptr ? pManager->getWorldOrigin().toLocal( data._capturePosition ) : data._capturePosition;
    }

    bool ReflectionProbeComponent::matchesCapturePosition( const ReflectionProbeAsset& data ) const
    {
        return ( computeLocalCapturePosition( data ) - getWorldPosition() ).getLength() <= MathUtil::kCoarseEpsilon;
    }

    const ReflectionProbeAsset* ReflectionProbeComponent::findProbeData() const
    {
        const ReflectionProbeAsset& data = _probeData.get();
        if ( data._listTexel.empty() )
            return nullptr;
        // 시차 보정 · 경계 블렌드는 축 정렬 상자 식이다. 구 · 무한 모양을 상자로 읽어 주지 않고(폴백 없음) 반사를 내지 않는다.
        if ( _volume._kind != VolumeShapeKind::Box )
        {
            SW_LOG_ERROR_ONCE_ID( "ReflectionProbe.ShapeNotBox", "반사 프로브의 모양은 상자(Box)여야 한다 - 이 프로브는 반사를 내지 않는다" );
            return nullptr;
        }
        // 프로브를 옮기고 다시 베이크하지 않았으면 옛 자리의 반사다 — 쓰지 않는다.
        if ( matchesCapturePosition( data ) == false )
            return nullptr;
        return &data;
    }

    bool ReflectionProbeComponent::applyProbeData( ReflectionProbeAsset&& data, string_view path )
    {
        const auto fitsHere = [this]( const ReflectionProbeAsset& candidate )
        { return matchesCapturePosition( candidate ); };
        const expected<void> assigned = _probeData.assignIfFits( std::move( data ), fitsHere, "captured at another position" );
        if ( assigned.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReflectionProbe.ReflectionProbeDataDoes", "Reflection probe data for '%#' does not fit this probe (%#)", string( path ).c_str(), assigned.error() );
            return false;
        }
        _probeDataPath = path;
        return true;
    }

    void ReflectionProbeComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        reloadProbeData();
    }

    void ReflectionProbeComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == hashed_string( "_probeDataPath" ) )
            reloadProbeData();
    }

    void ReflectionProbeComponent::reloadProbeData()
    {
        const expected<void> loaded = _probeData.reload( _probeDataPath );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReflectionProbe.ReflectionProbeDataCould", "Reflection probe data '%#' could not be loaded (%#) - the probe gives no reflection until it is baked again", _probeDataPath.c_str(),
                             loaded.error() );
            return;
        }
        if ( _probeDataPath.empty() == false && matchesCapturePosition( _probeData.get() ) == false )
            SW_LOG_ERROR_ID( "ReflectionProbe.ReflectionProbeDataCaptured", "Reflection probe data '%#' was captured at another position - bake the probe again", _probeDataPath.c_str() );
    }
} // namespace sw
