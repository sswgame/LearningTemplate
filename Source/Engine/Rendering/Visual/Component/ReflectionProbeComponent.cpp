#include "pch.h"

#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeFaceSet.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    ReflectionProbeComponent::ReflectionProbeComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _volume{ VolumeBox::make( float3{ 5.0f, 2.0f, 5.0f } ) }
        , _probeData{}
        , _bRealtime{ SW_FALSE }
        , _bRealtimeData{ SW_FALSE }
    {
    }

    bool ReflectionProbeComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        outBox = _volume.computeBounds( getWorldPosition(), 0.0f );
        return true;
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
        // 프로브를 옮기고 다시 베이크하지 않았으면 옛 자리의 반사다 — 쓰지 않는다. 실시간 데이터는 한 바퀴 뒤에 새 자리로 갈아 끼워지므로 견주지 않는다.
        if ( _bRealtimeData == SW_FALSE && matchesCapturePosition( data ) == false )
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
        _bRealtimeData = SW_FALSE;
        return true;
    }

    void ReflectionProbeComponent::setRealtime( bool bRealtime )
    {
        _bRealtime = bRealtime ? SW_TRUE : SW_FALSE;
        onPropertyChanged( SW_PROPERTY_NAME( ReflectionProbeComponent, _bRealtime ) );
    }

    ReflectionProbeFaceSet ReflectionProbeComponent::makeFaceSet( uint32 mipCount ) const
    {
        return ReflectionProbeFaceSet::make( getWorldPosition(), _captureResolution, _resolution, _bakeSampleCount, mipCount );
    }

    bool ReflectionProbeComponent::applyRealtimeProbeData( ReflectionProbeAsset&& data )
    {
        const auto acceptsAll = []( const ReflectionProbeAsset& )
        { return true; };
        const expected<void> assigned = _probeData.assignIfFits( std::move( data ), acceptsAll, "" );
        if ( assigned.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReflectionProbe.RealtimeDataInvalid", "실시간으로 찍은 반사 프로브 데이터를 쓸 수 없습니다(%#)", assigned.error() );
            return false;
        }
        _bRealtimeData = SW_TRUE;
        return true;
    }

    void ReflectionProbeComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        reloadProbeData();
    }

    void ReflectionProbeComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        const bool bSourceChanged = propertyName == SW_PROPERTY_NAME( ReflectionProbeComponent, _probeDataPath ) || propertyName == SW_PROPERTY_NAME( ReflectionProbeComponent, _bRealtime );
        if ( bSourceChanged )
            reloadProbeData();
    }

    void ReflectionProbeComponent::reloadProbeData()
    {
        _bRealtimeData              = SW_FALSE;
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
