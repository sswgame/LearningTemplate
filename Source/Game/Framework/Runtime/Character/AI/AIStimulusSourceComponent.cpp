#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

namespace sw
{
    namespace
    {
        // 층은 팀 × 종류마다 하나다. 이름이 층의 열쇠라 팀마다 이름이 다르다. 사용자 수 0 — 원천이 셀을 걸면 바로 맞추고, 읽는 쪽은 질의만 한다.
        const SpatialGridLayerDesc kArrStimulusLayer[AIStimulusSourceComponent::kTeamCount][kEnumCount<AIStimulusKind>] = {
            {{ "AIStimulusSight0", WorldPlane::XZ, 0 }, { "AIStimulusHearing0", WorldPlane::XZ, 0 }},
            {{ "AIStimulusSight1", WorldPlane::XZ, 0 }, { "AIStimulusHearing1", WorldPlane::XZ, 0 }},
            {{ "AIStimulusSight2", WorldPlane::XZ, 0 }, { "AIStimulusHearing2", WorldPlane::XZ, 0 }},
            {{ "AIStimulusSight3", WorldPlane::XZ, 0 }, { "AIStimulusHearing3", WorldPlane::XZ, 0 }},
        };
    } // namespace

    AIStimulusSourceComponent::AIStimulusSourceComponent( GameObject& owner )
        : Component{ owner }
        , _bVisible{ SW_TRUE }
        , _bClearPending{ SW_FALSE }
        , _noiseRadius{ 0.0f }
        , _arrEntry{}
    {
        setCanEverTick( false ); // 자리는 색인이 따라간다
    }

    const SpatialGridLayerDesc& AIStimulusSourceComponent::getLayer( uint8 team, AIStimulusKind kind )
    {
        SW_ASSERT( team < kTeamCount && kind < AIStimulusKind::Count );
        return kArrStimulusLayer[team < kTeamCount ? team : 0][static_cast<size_t>( kind )];
    }

    void AIStimulusSourceComponent::setTeam( uint8 team )
    {
        if ( team == _team )
            return;
        _team = team;
        refreshIndex();
    }

    void AIStimulusSourceComponent::onPostLoad()
    {
        Component::onPostLoad();
        refreshIndex(); // 세이브를 읽어 다시 만든 원천은 기본값으로 먼저 등록된다. 읽은 팀 · 보임으로 층을 다시 고른다
    }

    void AIStimulusSourceComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        refreshIndex();
    }

    void AIStimulusSourceComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        addToIndex( manager );
    }

    void AIStimulusSourceComponent::onUnregister( GameObjectManager& manager )
    {
        removeFromIndex( manager );
        Component::onUnregister( manager );
    }

    void AIStimulusSourceComponent::refreshIndex()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || isRegistered() == false )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( AIStimulusSourceComponent& component )
        {
            GameObjectManager* pTarget = component.findMutableManager();
            if ( pTarget == nullptr )
                return;
            component.removeFromIndex( *pTarget );
            component.addToIndex( *pTarget );
        } );
    }

    void AIStimulusSourceComponent::addToIndex( GameObjectManager& manager )
    {
        // 위치가 없는 원천(씬 컴포넌트 없음)은 색인에 오르지 않는다.
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        if ( _team >= kTeamCount )
        {
            SW_LOG_ERROR_ID( "AIStimulusSourceComponent.TeamOutOfRange", "AI stimulus source '%#' has team %# but the index has only %# teams - it is not registered", getOwner().getName().c_str(),
                             static_cast<int32>( _team ), static_cast<int32>( kTeamCount ) );
            return;
        }
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        if ( _bVisible )
        {
            const SpatialGridLayerDesc& sightLayer = getLayer( _team, AIStimulusKind::Sight );
            grid.requireCellSize( sightLayer, kCellSize );
            _arrEntry[static_cast<size_t>( AIStimulusKind::Sight )] = grid.add( sightLayer, *this, *pScene, 0.0f );
        }
        const SpatialGridLayerDesc& hearingLayer = getLayer( _team, AIStimulusKind::Hearing );
        grid.requireCellSize( hearingLayer, kCellSize );
        _arrEntry[static_cast<size_t>( AIStimulusKind::Hearing )] = grid.add( hearingLayer, *this, *pScene, _noiseRadius );
    }

    void AIStimulusSourceComponent::removeFromIndex( GameObjectManager& manager )
    {
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        for ( SlotHandle& entry : _arrEntry )
        {
            grid.remove( entry );
        }
    }

    void AIStimulusSourceComponent::reportNoise( float32 radius )
    {
        _bClearPending = SW_FALSE; // 거두기를 미룬 뒤에 새로 낸 소리는 남는다
        _noiseRadius   = MathUtil::max( radius, 0.0f );
        applyHearingExtent();
    }

    void AIStimulusSourceComponent::clearNoise()
    {
        _bClearPending                    = SW_TRUE;
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
        {
            reportNoise( 0.0f );
            return;
        }
        // 틱 안에서 바로 0 으로 만들면, 색인 반 크기는 틱 뒤에야 서므로 틱 뒤 큐의 프레임 시스템(`InfectedSystem`)이 한 번도 듣지 못한다. 미룬 일은 그 뒤에 돈다.
        pManager->executeOrDeferPostTickOnComponent( *this, []( AIStimulusSourceComponent& component )
        {
            if ( component._bClearPending == SW_TRUE )
                component.reportNoise( 0.0f );
        } );
    }

    void AIStimulusSourceComponent::applyHearingExtent()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _arrEntry[static_cast<size_t>( AIStimulusKind::Hearing )].isValid() == false )
            return;
        // 틱(워커)에서도 불린다 — 색인은 게임 스레드에서만 고친다(`InteractableComponent::syncSpatialExtent` 와 같다).
        pManager->executeOrDeferPostTickOnComponent( *this, []( AIStimulusSourceComponent& component )
        {
            GameObjectManager* pTarget = component.findMutableManager();
            const SlotHandle   entry   = component._arrEntry[static_cast<size_t>( AIStimulusKind::Hearing )];
            if ( pTarget != nullptr && entry.isValid() )
                pTarget->getSubsystem<SceneSpatialGridSubsystem>().setExtent( entry, component._noiseRadius );
        } );
    }

    void AIStimulusSourceComponent::collectStimuli( const GameObjectManager& manager, uint8 ownTeam, const float3& eye, float32 range, float32 hearingScale, vector<AIStimulus>& outListStimulus, vector<Component*>& inoutListKey )
    {
        outListStimulus.clear();
        const SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        for ( uint8 team = 0; team < kTeamCount; ++team )
        {
            if ( team == ownTeam )
                continue;
            for ( size_t kindIndex = 0; kindIndex < kEnumCount<AIStimulusKind>; ++kindIndex )
            {
                const SpatialGridLayerDesc& layer = kArrStimulusLayer[team][kindIndex];
                if ( grid.isActive( layer ) == false )
                    continue;
                float32 planeX{ 0.0f };
                float32 planeY{ 0.0f };
                SceneSpatialGridSubsystem::projectToPlane( layer, eye, planeX, planeY );
                // 소리 층은 항목 반 크기가 소리 반경이라 같은 상자로 "상자 + 반경 안" 이 걸린다. 밝은 귀는 반경 × 배율까지 들으므로 넘는 몫만큼 상자를 넓힌다.
                const bool    bHearing = kindIndex == static_cast<size_t>( AIStimulusKind::Hearing );
                const float32 half     = bHearing && hearingScale > 1.0f ? range + ( hearingScale - 1.0f ) * grid.getMaxExtent( layer ) : range;
                grid.query( layer, planeX - half, planeY - half, planeX + half, planeY + half, inoutListKey );
                for ( Component* pKey : inoutListKey )
                {
                    // 이 층들의 열쇠는 원천 자신이다(`onRegister`). 해제가 항목을 빼므로 살아 있다.
                    const AIStimulusSourceComponent& source = *static_cast<const AIStimulusSourceComponent*>( pKey );
                    const GameObject&                owner  = source.getOwner();
                    const SceneComponent*            pScene = source.findOwnerScene();
                    if ( pScene == nullptr )
                        continue;
                    const float3 position = pScene->getWorldPosition();
                    if ( kindIndex == static_cast<size_t>( AIStimulusKind::Sight ) )
                    {
                        if ( TargetFilter::isSelectable( owner ) )
                            outListStimulus.push_back( AIStimulus::makeSight( position, owner.getHandle().value() ) );
                    }
                    else if ( source._noiseRadius > 0.0f )
                    {
                        outListStimulus.push_back( AIStimulus::makeHearing( position, owner.getHandle().value(), source._noiseRadius ) ); // 조용한 원천은 소리 자극이 아니다
                    }
                }
            }
        }
    }
} // namespace sw
