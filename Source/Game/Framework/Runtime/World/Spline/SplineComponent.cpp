#include "pch.h"

#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 굳힌 월드 조절점을 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentRegistrar<SplineComponent> s_splineComponentStateRegistration{ "SplineComponent" };
    } // namespace

    SplineComponent::SplineComponent()
        : _bClosed{ SW_FALSE }
        , _localPath{}
        , _worldPath{}
        , _restore{}
        , _pathRevision{ 0 }
    {
    }

    void SplineComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        rebuildLocalPath();
        bakeWorldPath();
        (void)_restore.open( *this ); // 받은 상태가 있으면 `onStateApplied` 가 읽은 점으로 다시 세운다
    }

    void SplineComponent::onEndPlay()
    {
        _restore.close();
        SceneComponent::onEndPlay();
    }

    void SplineComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        rebuildLocalPath();
        bakeWorldPath();
    }

    void SplineComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false || restoreBakedWorldPath() == false )
            bakeWorldPath();
    }

    void SplineComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    bool SplineComponent::restoreBakedWorldPath()
    {
        if ( _listBakedWorldPoint.size() != _listControlPoint.size() )
            return false;
        ++_pathRevision;
        (void)_worldPath.initialize( _listBakedWorldPoint, _type, _bClosed, _samplesPerSegment ); // 실패하면 `initialize` 가 이미 비웠다
        return true;
    }

    void SplineComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        rebuildLocalPath();
        bakeWorldPath();
    }

    void SplineComponent::setControlPoints( const vector<float3>& listControlPoint, SplineKind type, bool bClosed )
    {
        _listControlPoint = listControlPoint;
        _type             = type;
        _bClosed          = bClosed;
        rebuildLocalPath();
        bakeWorldPath();
    }

    void SplineComponent::onWorldOriginShifted( const float3& delta )
    {
        // 길은 굳힌 자리에 남는다(곡선을 단 오브젝트가 그 길을 따라 움직여도). 지금 변환으로 다시 굳히면 움직인 만큼 밀리므로 굳힌 점만 옮긴다.
        for ( float3& point : _listBakedWorldPoint )
        {
            point += delta;
        }
        if ( restoreBakedWorldPath() == false )
            bakeWorldPath();
    }

    void SplineComponent::rebuildLocalPath()
    {
        (void)_localPath.initialize( _listControlPoint, _type, _bClosed, _samplesPerSegment ); // 실패하면 `initialize` 가 이미 비웠다
    }

    void SplineComponent::bakeWorldPath()
    {
        ++_pathRevision;
        _listBakedWorldPoint = _listControlPoint;
        if ( getOwner() != nullptr )
        {
            const float4x4 worldMatrix = getWorldMatrix();
            for ( float3& point : _listBakedWorldPoint )
            {
                point = float3::transform( point, worldMatrix );
            }
        }
        if ( _worldPath.initialize( _listBakedWorldPoint, _type, _bClosed, _samplesPerSegment ) == false )
            _worldPath.clear();
    }
} // namespace sw
