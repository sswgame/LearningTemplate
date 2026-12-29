#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/AI/NoiseMaskComponent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    AIPerception::AIPerception()
        : _settings{}
        , _listTarget{}
        , _listCandidate{}
        , _listThroughLink{}
        , _listQueryKey{}
        , _worldOrigin{}
        , _sightScale{ 1.0f }
        , _bBlinded{ SW_FALSE }
        , _bDeafened{ SW_FALSE }
    {
    }

    void AIPerception::sense( const GameObjectManager& manager, uint8 ownTeam, const float3& eyePosition, const float3& forward, const NavGrid* pGrid, float32 deltaTime )
    {
        // 감지는 오브젝트의 새 자리로 하므로 기억도 같은 원점으로 맞춘다(처음 부를 때는 기억이 비어 있다).
        const double3& origin = manager.getWorldOrigin()._position;
        const float3   moved{ static_cast<float32>( _worldOrigin._x - origin._x ), static_cast<float32>( _worldOrigin._y - origin._y ), static_cast<float32>( _worldOrigin._z - origin._z ) };
        for ( AIPerceivedTarget& target : _listTarget )
        {
            target._lastKnownPosition = target._lastKnownPosition + moved;
        }
        _worldOrigin = origin;
        // 모래폭풍 같은 날씨는 안개에 시야 배율을 싣는다(`WeatherSceneTarget::SightRange`). 안개가 없는 씬은 1 이다.
        const FogComponent* pFog = manager.getComponentRegistry().findUniqueActive<FogComponent>();
        _sightScale              = pFog != nullptr ? pFog->getSightScale() : 1.0f;
        const float32 range      = MathUtil::max( _settings._sightRange, _settings._loseSightRange );
        AIStimulusSourceComponent::collectStimuli( manager, ownTeam, eyePosition, range, _settings._hearingScale, _listCandidate, _listQueryKey );
        reachThroughLinks( manager, ownTeam, eyePosition, range );
        // 연막에 가린 몸과 큰 소음원에 덮인 소리는 뺀다. 연막 · 소음원을 도는 값이 크므로 거리 · 각만으로 못 느낄 것을 먼저 뺀다(아래 판정과 같은 조건)
        VectorUtil::removeIf( _listCandidate, [this, &manager, &eyePosition, &forward]( const AIStimulus& stimulus )
        {
            const float3& position = stimulus.getPosition();
            if ( stimulus.getType() == AIStimulusType::Hearing )
            {
                const bool bAudible = _bDeafened == SW_FALSE && float3::getDistance( eyePosition, position ) <= stimulus.getNoiseRadius() * _settings._hearingScale;
                return bAudible == false || NoiseMaskComponent::isMasked( manager, position, stimulus.getNoiseRadius() );
            }
            const AIPerceivedTarget* pTarget      = findTarget( stimulus.getID() );
            const bool               bAlreadySeen = pTarget != nullptr && pTarget->_bSeen != SW_FALSE;
            const bool               bInView      = _bBlinded == SW_FALSE && canSee( eyePosition, forward, position, nullptr, bAlreadySeen );
            return bInView == false || SmokeCloudComponent::computeTransmittance( manager, eyePosition, position ) < _settings._minSightTransmittance;
        } );
        sense( eyePosition, forward, _listCandidate, pGrid, deltaTime );
    }

    bool AIPerception::canSee( const float3& eyePosition, const float3& forward, const float3& target, const NavGrid* pGrid, bool bAlreadySeen ) const
    {
        const float3  toTarget = float3{ target._x - eyePosition._x, 0.0f, target._z - eyePosition._z };
        const float32 distance = toTarget.getLength();
        const float32 range    = ( bAlreadySeen ? MathUtil::max( _settings._sightRange, _settings._loseSightRange ) : _settings._sightRange ) * _sightScale;
        if ( distance > range )
            return false;
        if ( distance > _settings._peripheralRange )
        {
            const float3  flatForward{ forward._x, 0.0f, forward._z };
            const float32 forwardLength = flatForward.getLength();
            if ( forwardLength > MathUtil::kEpsilon && toTarget.dot( flatForward ) / ( distance * forwardLength ) < MathUtil::cos( _settings._sightHalfAngle.radians() ) )
                return false;
        }
        return hasGridLineOfSight( eyePosition, target, pGrid );
    }

    bool AIPerception::hasGridLineOfSight( const float3& eyePosition, const float3& target, const NavGrid* pGrid ) const
    {
        if ( pGrid == nullptr )
            return true;
        const WorldOrigin origin{ _worldOrigin }; // 격자는 절대 자리다(눈 · 대상은 씬 자리)
        return pGrid->hasLineOfSight( pGrid->computeCell( origin.toAbsolute( eyePosition ) ), pGrid->computeCell( origin.toAbsolute( target ) ) );
    }

    void AIPerception::reachThroughLinks( const GameObjectManager& manager, uint8 ownTeam, const float3& eyePosition, float32 range )
    {
        const auto listLink = manager.getComponentRegistry().getAll<SceneLinkComponent>();
        bool       bAnyOpen = false;
        for ( const SceneLinkComponent* pLink : listLink )
        {
            if ( pLink->getState() != SceneLinkState::Open || pLink->isActiveInHierarchy() == false )
                continue;
            bAnyOpen                                   = true;
            const optional<SceneLinkTransform> through = pLink->computeTransform();
            if ( through.has_value() == false || float3::getDistance( eyePosition, through->_entryPosition ) > range )
                continue;
            // 건너편의 원천은 눈을 둔 상자에 없다 — 눈을 출구로 옮긴 자리 둘레에서 고른다. 겹쳐 고른 것은 같은 id 라 기억이 하나다
            AIStimulusSourceComponent::collectStimuli( manager, ownTeam, through->transformPoint( eyePosition ), range, _settings._hearingScale, _listThroughLink, _listQueryKey );
            _listCandidate.insert( _listCandidate.end(), _listThroughLink.begin(), _listThroughLink.end() );
        }
        if ( bAnyOpen == false )
            return; // 링크가 없거나 모두 닫힌 씬은 후보마다 경로를 찾을 까닭이 없다
        for ( AIStimulus& stimulus : _listCandidate )
        {
            const optional<SceneLinkComponent::Path> path = SceneLinkComponent::findShortestPath( manager, eyePosition, stimulus.getPosition() );
            if ( path.has_value() )
                stimulus = AIStimulus::makeThroughLink( stimulus, path->_apparentPosition, path->_entryPoint );
        }
    }

    void AIPerception::sense( const float3& eyePosition, const float3& forward, const vector<AIStimulus>& listCandidate, const NavGrid* pGrid, float32 deltaTime )
    {
        for ( AIPerceivedTarget& target : _listTarget )
        {
            target._age += deltaTime;
            target._bWasSeen = target._bSeen;
            target._bSeen    = SW_FALSE; // 이번에 시각이 다시 잡지 않으면 안 보이는 것이다(후보에 없거나 소리만 난 대상)
            target._bHeard   = SW_FALSE;
        }
        for ( const AIStimulus& stimulus : listCandidate )
        {
            AIPerceivedTarget* pTarget = VectorUtil::findBy<&AIPerceivedTarget::_id>( _listTarget, stimulus.getID() );
            const bool         bSight  = stimulus.getType() == AIStimulusType::Sight;
            if ( ( bSight ? _bBlinded : _bDeafened ) == SW_TRUE )
                continue;
            const bool bAlreadySeen = pTarget != nullptr && pTarget->_bWasSeen != SW_FALSE;
            const bool bSeen        = bSight && canSee( eyePosition, forward, stimulus.getPosition(), nullptr, bAlreadySeen ) && hasGridLineOfSight( eyePosition, stimulus.getSightEnd(), pGrid );
            const bool bHeard       = bSight == false && float3::getDistance( eyePosition, stimulus.getPosition() ) <= stimulus.getNoiseRadius() * _settings._hearingScale;
            if ( bSeen == false && bHeard == false )
                continue;
            if ( pTarget == nullptr )
            {
                _listTarget.push_back( AIPerceivedTarget{} );
                pTarget      = &_listTarget.back();
                pTarget->_id = stimulus.getID();
            }
            pTarget->_lastKnownPosition = stimulus.getPosition();
            pTarget->_age               = 0.0f;
            if ( bSeen )
                pTarget->_bSeen = SW_TRUE;
            if ( bHeard )
                pTarget->_bHeard = SW_TRUE;
        }
        // 오래된 기억은 잊는다.
        VectorUtil::removeIf( _listTarget, [this]( const AIPerceivedTarget& target )
        { return target._age > _settings._memoryDuration.toSecondsFloat32(); } );
    }

    const AIPerceivedTarget* AIPerception::findTarget( uint64 id ) const
    {
        return VectorUtil::findBy<&AIPerceivedTarget::_id>( _listTarget, id );
    }

    const AIPerceivedTarget* AIPerception::findNearestSeen( const float3& origin ) const
    {
        const AIPerceivedTarget* pNearest = nullptr;
        float32                  best     = MathUtil::kMaxFloat;
        for ( const AIPerceivedTarget& target : _listTarget )
        {
            const float32 distance = float3::getDistance( origin, target._lastKnownPosition );
            if ( target._bSeen != SW_FALSE && distance < best )
            {
                best     = distance;
                pNearest = &target;
            }
        }
        return pNearest;
    }

    void AIPerception::remapObjectIDs( const StateIO& io )
    {
        for ( AIPerceivedTarget& target : _listTarget )
        {
            io.remapObjectID( target._id );
        }
    }

    void AIPerception::serializeState( StateIO& io )
    {
        // 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다 — 절대로 싣고, 읽은 기억은 원점 0 기준이다(다음 감지가 지금 원점으로 옮긴다).
        const WorldOrigin origin{ _worldOrigin };
        io.list( _listTarget, static_cast<uint32>( sizeof( float3 ) + sizeof( uint64 ) + sizeof( float32 ) + 3 ), [&io, &origin]( AIPerceivedTarget& target )
        {
            float3 position = origin.toAbsolute( target._lastKnownPosition );
            io.value( position );
            io.validate( position.isFinite() ); // 기억한 자리는 블랙보드를 지나 이동 목적지가 된다 — NaN 이 길찾기에 닿지 않게 읽기에서 거절한다
            io.value( target._id );
            io.value( target._age );
            io.validate( target._age >= 0.0f );
            io.flag( target._bSeen );
            io.flag( target._bHeard );
            io.flag( target._bWasSeen );
            if ( io.isReading() )
                target._lastKnownPosition = position;
        } );
        if ( io.isReading() )
            _worldOrigin = double3{};
    }

    namespace
    {
        constexpr float32 kSunDistance = 100.0f;
    } // namespace

    float32 LightExposure::computeExposure( const GameObjectManager& manager, const float3& position, bool bOcclusion, uint64 ignoreObjectID )
    {
        float32 exposure = 0.0f;
        // 빛은 씬의 컴포넌트 레지스트리가 종류별 칸으로 든다(`LightComponent::onRegister`). 씬을 훑지 않고 오브젝트마다 컴포넌트를 세 번 찾지 않는다.
        // 칸 번호가 곧 빛 종류라 그 칸의 항목은 그 타입이다. 활성(`isActive`)은 소유 오브젝트의 계층 활성을 함께 본다.
        const ComponentRegistry& registry = manager.getComponentRegistry();
        for ( const LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( LightType::Directional ) ) )
        {
            const DirectionalLightComponent* pSun = static_cast<const DirectionalLightComponent*>( pLight );
            if ( pSun->isPendingDestroy() || pSun->isActiveInHierarchy() == false )
                continue;
            const float3 toward = position - pSun->getLightDirection().normalized() * kSunDistance;
            if ( bOcclusion == false || ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( position, toward, ignoreObjectID, pSun->getOwner().getObjectID() ) )
                exposure += pSun->getIntensity();
        }
        for ( const LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( LightType::Point ) ) )
        {
            const PointLightComponent* pPoint            = static_cast<const PointLightComponent*>( pLight );
            const bool                 bPointLightActive = pPoint->isPendingDestroy() == false && pPoint->isActiveInHierarchy() && pPoint->getRadius() > 0.0f;
            if ( bPointLightActive == false )
                continue;
            const float32 distance = float3::getDistance( position, pPoint->getLightPosition() );
            const float32 falloff  = MathUtil::max( 0.0f, 1.0f - distance / pPoint->getRadius() );
            const bool    bBlocked = bOcclusion && falloff > 0.0f && ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( position, pPoint->getLightPosition(), ignoreObjectID, pPoint->getOwner().getObjectID() ) == false;
            if ( bBlocked == false )
                exposure += pPoint->getIntensity() * falloff * falloff;
        }
        for ( const LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( LightType::Spot ) ) )
        {
            const SpotLightComponent* pSpot            = static_cast<const SpotLightComponent*>( pLight );
            const bool                bSpotLightActive = pSpot->isPendingDestroy() == false && pSpot->isActiveInHierarchy() && pSpot->getRadius() > 0.0f;
            if ( bSpotLightActive == false )
                continue;
            const float3  offset   = position - pSpot->getLightPosition();
            const float32 distance = offset.getLength();
            const float32 falloff  = MathUtil::max( 0.0f, 1.0f - distance / pSpot->getRadius() );
            const bool    bInCone  = distance <= MathUtil::kLooseEpsilon || pSpot->getLightDirection().normalized().dot( offset / distance ) >= MathUtil::cos( pSpot->getOuterConeAngle() );
            const bool    bReaches = bInCone && falloff > 0.0f; // 광선은 닿을 수 있는 등에만 쏜다
            if ( bReaches == false )
                continue;
            if ( bOcclusion == false || ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( position, pSpot->getLightPosition(), ignoreObjectID, pSpot->getOwner().getObjectID() ) )
                exposure += pSpot->getIntensity() * falloff * falloff;
        }
        return exposure;
    }
} // namespace sw
