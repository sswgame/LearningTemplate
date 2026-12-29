#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/GuardDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct GuardDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDGU" };
            /** @brief 기억 시간입니다. 시나리오가 3 초 안에 잊기를 기다리므로 감각 기본값(5 초)보다 짧다. */
            static constexpr Duration kMemoryDuration = Duration::fromSeconds( 2 );

            static AIPerceptionSettings makePerceptionSettings()
            {
                AIPerceptionSettings settings;
                settings._memoryDuration = kMemoryDuration;
                return settings;
            }
        };
    } // namespace

    GuardDemoComponent::GuardDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _perceptionSettings{ GuardDemoComponentInternal::makePerceptionSettings() }
        , _perception{}
        , _lockOn{}
        , _sightGrid{}
    {
    }

    GuardDemoComponent::~GuardDemoComponent() = default;

    bool GuardDemoComponent::startGame()
    {
        if ( _sightGrid.initialize( _gridSize, _gridSize, _gridCellSize, _gridOrigin ) == false )
            return false; // 격자가 까닭을 남겼다
        vector<const GameObject*> listWall;
        std::as_const( *findManager() ).collectGameObjectsByBaseName( _wallName.view(), listWall );
        for ( const GameObject* pWall : listWall )
        {
            const SceneComponent* pScene = pWall->getPrimarySceneComponent();
            if ( pScene == nullptr )
                continue;
            const int2 cell = _sightGrid.computeCell( findManager()->getWorldOrigin().toAbsolute( pScene->getWorldPosition() ) ); // 격자는 절대 자리다
            if ( _sightGrid.isInside( cell ) )
                _sightGrid.setBlocked( cell._x, cell._y, true );
        }

        _perception.setSettings( _perceptionSettings );
        _perception.clearAll();

        LockOnRules lockOn;
        lockOn._maxDistance    = _lockMaxDistance;
        lockOn._breakDistance  = _lockBreakDistance;
        lockOn._lostSightGrace = _lockLostSightGrace;
        _lockOn.setSettings( lockOn );
        _lockOn.release();
        return true;
    }

    bool GuardDemoComponent::tryGetEye( float3& outEye, float3& outForward ) const
    {
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        outEye     = pScene->getWorldPosition();
        outForward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
        return true;
    }

    void GuardDemoComponent::collectLockOnCandidates( vector<LockOnCandidate>& outListCandidate ) const
    {
        outListCandidate.clear();
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            LockOnCandidate candidate;
            candidate._position = target._lastKnownPosition;
            candidate._id       = target._id;
            candidate._bVisible = target._bSeen;
            outListCandidate.push_back( candidate );
        }
    }

    hashed_string GuardDemoComponent::findName( uint64 objectID ) const
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pObject  = pManager != nullptr ? pManager->resolveGameObject( GameObjectHandle::fromValue( objectID ) ) : nullptr;
        return pObject != nullptr ? pObject->getName() : hashed_string{};
    }

    void GuardDemoComponent::updateGame( GameSeconds frameTime )
    {
        const float32            deltaTime = frameTime.count();
        const GameObjectManager* pManager  = findManager();
        float3                   eye{};
        float3                   forward{};
        if ( pManager == nullptr || tryGetEye( eye, forward ) == false )
            return;
        FlashReactionComponent::applyTo( _perception, getOwner() );
        _perception.sense( *pManager, static_cast<uint8>( _team ), eye, forward, &_sightGrid, deltaTime );

        const AIPerceivedTarget* pSeen = _perception.findNearestSeen( eye );
        _seenTarget                    = findName( pSeen != nullptr ? pSeen->_id : 0 );
        _heardTarget                   = hashed_string{};
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            if ( target._bHeard == SW_TRUE )
                _heardTarget = findName( target._id );
        }
        _rememberedCount = static_cast<int32>( _perception.getTargets().size() );

        vector<LockOnCandidate> listCandidate;
        collectLockOnCandidates( listCandidate );
        (void)_lockOn.update( eye, listCandidate, deltaTime ); // 풀렸으면 아래가 빈 이름으로 적는다
        refreshLockedTarget();
    }

    bool GuardDemoComponent::tryGetEyeAndCandidates( float3& outEye, float3& outForward, vector<LockOnCandidate>& outListCandidate ) const
    {
        if ( tryGetEye( outEye, outForward ) == false )
            return false;
        collectLockOnCandidates( outListCandidate );
        return true;
    }

    bool GuardDemoComponent::lockOnBestTarget()
    {
        float3                  eye{};
        float3                  forward{};
        vector<LockOnCandidate> listCandidate;
        if ( tryGetEyeAndCandidates( eye, forward, listCandidate ) == false )
            return false;
        const bool bLocked = _lockOn.pickBest( eye, forward, listCandidate ) != 0;
        refreshLockedTarget();
        return bLocked;
    }

    void GuardDemoComponent::cycleLockOnTarget( int32 direction )
    {
        float3                  eye{};
        float3                  forward{};
        vector<LockOnCandidate> listCandidate;
        if ( tryGetEyeAndCandidates( eye, forward, listCandidate ) == false )
            return;
        (void)_lockOn.cycle( eye, forward, listCandidate, direction ); // 그쪽에 없으면 그대로다
        refreshLockedTarget();
    }

    void GuardDemoComponent::clearLockOn()
    {
        _lockOn.release();
        refreshLockedTarget();
    }

    void GuardDemoComponent::serializeGameState( StateIO& io )
    {
        // 감각의 기억 · 록온 대상은 런타임 id 라 저장하지 않는다 — 불러온 판이 다음 프레임에 다시 본다.
        io.header( GuardDemoComponentInternal::kStateFormat );
        io.end();
    }
} // namespace sw
