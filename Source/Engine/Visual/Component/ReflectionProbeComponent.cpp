#include "pch.h"

#include "Engine/Visual/Component/ReflectionProbeComponent.h"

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
        : _probeData{}
    {
    }

    bool ReflectionProbeComponent::computeStreamingBounds( AABB& outBox ) const
    {
        outBox = AABB::fromCenterHalfSize( getWorldPosition(), _extent * 0.5f );
        return true;
    }

    void ReflectionProbeComponent::setExtent( const float3& extent )
    {
        _extent = float3::max( extent, float3{ 0.0f, 0.0f, 0.0f } );
        onPropertyChanged( hashed_string( "_extent" ) );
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
