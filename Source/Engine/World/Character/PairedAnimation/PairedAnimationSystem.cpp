#include "pch.h"

#include "Engine/World/Character/PairedAnimation/PairedAnimationSystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSessionSnapshot.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

namespace sw
{
    PairedAnimationSystem::PairedAnimationSystem()
        : _sessions{}
        , _sessionIDAllocator{}
        , _userCount{ 0 }
    {
    }

    PairedAnimationSystem* PairedAnimationSystem::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<PairedAnimationSystem>();
    }

    PairedAnimationSystem& PairedAnimationSystem::getOrCreate( GameObjectManager& manager )
    {
        return manager.getOrCreateFrameSystem<PairedAnimationSystem>();
    }

    bool PairedAnimationSystem::unregisterUser()
    {
        // 배포에서도 막는다. 짝 없는 해제가 0 아래로 감기면 시스템이 다시는 내려가지 않는다.
        if ( SW_ENSURE( _userCount > 0, "PairedAnimationSystem::unregisterUser without registerUser" ) == false )
            return false;
        --_userCount;
        return _userCount == 0;
    }

    void PairedAnimationSystem::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        // 지난 프레임에 끝난 세션은 그 프레임 동안 조회됐다. 이제 뺀다.
        VectorUtil::removeIf( _sessions, []( const unique_ptr<PairedAnimationSession>& session )
        { return session->isPlaying() == false; } );
        for ( unique_ptr<PairedAnimationSession>& session : _sessions )
        {
            session->update( manager, deltaTime.count() );
        }
    }

    SceneFrameAccess PairedAnimationSystem::getFrameAccess() const
    {
        SceneFrameAccess access{};
        access._writes        = { SceneDataKind::AnimatorState, SceneDataKind::Transform };
        access._reads         = { SceneDataKind::AnimatorState, SceneDataKind::Transform };
        access._readsPrevious = { SceneDataKind::Structure };
        // 감사(병렬 불안전): 세션이 애니메이터 · 트랜스폼 계층을 직접 쓰고 알림(게임 코드 델리게이트)을 부른다 — 계층 쓰기는 게임 스레드 전용이라 게임 스레드에 둔다.
        return access;
    }

    PairedAnimationStartResult PairedAnimationSystem::startSession( GameObjectManager& manager, shared_ptr<const PairedAnimationDef> def, const vector<PairedAnimationBinding>& bindings,
                                                                    uint32& outSessionID )
    {
        outSessionID = 0;
        SW_ASSERT( def != nullptr );
        for ( const PairedAnimationBinding& binding : bindings )
        {
            if ( isParticipant( binding._animator ) )
                return PairedAnimationStartResult::ParticipantBusy;
        }
        unique_ptr<PairedAnimationSession> session = sw::make_unique<PairedAnimationSession>( _sessionIDAllocator.getNextValue(), std::move( def ) );
        const PairedAnimationStartResult   result  = session->start( manager, bindings );
        if ( result != PairedAnimationStartResult::Started )
            return result;
        outSessionID = _sessionIDAllocator.allocate();
        _sessions.push_back( std::move( session ) );
        return result;
    }

    bool PairedAnimationSystem::matchesSelect( GameObjectManager& manager, const PairedAnimationDef& def, const vector<PairedAnimationBinding>& bindings )
    {
        const PairedAnimationSelectDef* pSelect = def.findSelect();
        if ( pSelect == nullptr )
            return true;
        const hashed_string&                        anchorRole = def.getRoles()[def.getAnchorRoleIndex()]._name;
        TComponentHandle<SkeletalAnimatorComponent> anchor{};
        TComponentHandle<SkeletalAnimatorComponent> selected{};
        for ( const PairedAnimationBinding& binding : bindings )
        {
            if ( binding._role == anchorRole )
                anchor = binding._animator;
            else if ( binding._role == pSelect->_role )
                selected = binding._animator;
        }
        const SkeletalAnimatorComponent* pAnchor       = anchor.isValid() ? manager.resolveComponent( anchor ) : nullptr;
        const SkeletalAnimatorComponent* pSelected     = selected.isValid() ? manager.resolveComponent( selected ) : nullptr;
        const SceneComponent*            pAnchorRoot   = pAnchor != nullptr ? pAnchor->findOwnerScene() : nullptr;
        const SceneComponent*            pSelectedRoot = pSelected != nullptr ? pSelected->findOwnerScene() : nullptr;
        if ( pAnchorRoot == nullptr || pSelectedRoot == nullptr )
            return false;
        return def.matchesSelect( pAnchorRoot->getWorldMatrix(), pSelectedRoot->getWorldPosition() );
    }

    PairedAnimationStartResult PairedAnimationSystem::startMatchingSession( GameObjectManager& manager, const vector<shared_ptr<const PairedAnimationDef>>& defs,
                                                                            const vector<PairedAnimationBinding>& bindings, uint32& outSessionID, uint32& outSetIndex )
    {
        outSessionID = 0;
        outSetIndex  = constant::invalid_index::kUint32;
        for ( size_t setIndex = 0; setIndex < defs.size(); ++setIndex )
        {
            SW_ASSERT( defs[setIndex] != nullptr );
            if ( matchesSelect( manager, *defs[setIndex], bindings ) == false )
                continue;
            outSetIndex = static_cast<uint32>( setIndex );
            return startSession( manager, defs[setIndex], bindings, outSessionID );
        }
        return PairedAnimationStartResult::NoMatchingSet;
    }

    PairedAnimationStartResult PairedAnimationSystem::restoreSession( GameObjectManager& manager, shared_ptr<const PairedAnimationDef> def, const vector<PairedAnimationBinding>& bindings,
                                                                      const PairedAnimationSessionSnapshot& snapshot )
    {
        SW_ASSERT( def != nullptr );
        // 0 은 "없음" 이고 최댓값은 다음 번호(+1)가 0 으로 넘친다
        if ( snapshot._sessionID == 0 || snapshot._sessionID == UINT32_MAX )
        {
            SW_LOG_ERROR_ID( "PairedAnimation.PairedAnimationSnapshotNo", "Paired animation snapshot has no usable session id" );
            return PairedAnimationStartResult::InvalidSnapshot;
        }
        size_t endedIndex = _sessions.size(); // 같은 id 로 끝나 아직 빠지지 않은 세션(없으면 끝 인덱스)
        for ( size_t sessionIndex = 0; sessionIndex < _sessions.size(); ++sessionIndex )
        {
            if ( _sessions[sessionIndex]->getID() != snapshot._sessionID )
                continue;
            if ( _sessions[sessionIndex]->isPlaying() )
                return PairedAnimationStartResult::SessionIDInUse;
            endedIndex = sessionIndex;
        }
        for ( const PairedAnimationBinding& binding : bindings )
        {
            if ( isParticipant( binding._animator ) )
                return PairedAnimationStartResult::ParticipantBusy;
        }
        unique_ptr<PairedAnimationSession> session = sw::make_unique<PairedAnimationSession>( snapshot._sessionID, std::move( def ) );
        const PairedAnimationStartResult   result  = session->restore( manager, bindings, snapshot );
        if ( result != PairedAnimationStartResult::Started )
            return result;
        if ( _sessionIDAllocator.getNextValue() <= snapshot._sessionID )
            _sessionIDAllocator.restore( snapshot._sessionID + 1 );
        if ( endedIndex < _sessions.size() )
            _sessions[endedIndex] = std::move( session );
        else
            _sessions.push_back( std::move( session ) );
        return result;
    }

    void PairedAnimationSystem::abortSession( GameObjectManager& manager, uint32 sessionID )
    {
        for ( unique_ptr<PairedAnimationSession>& session : _sessions )
        {
            if ( session->getID() == sessionID )
                session->abort( manager );
        }
    }

    void PairedAnimationSystem::dropSession( uint32 sessionID )
    {
        VectorUtil::removeIf( _sessions, [sessionID]( const unique_ptr<PairedAnimationSession>& session )
        { return session->getID() == sessionID; } );
    }

    void PairedAnimationSystem::collectRoleObjects( uint32 sessionID, const GameObjectManager& manager, vector<GameObjectHandle>& outRoleObjects ) const
    {
        outRoleObjects.clear();
        const PairedAnimationSession* pSession = findSession( sessionID );
        if ( pSession == nullptr )
            return;
        const uint32 roleCount = static_cast<uint32>( pSession->getDef().getRoles().size() );
        outRoleObjects.reserve( roleCount );
        for ( uint32 roleIndex = 0; roleIndex < roleCount; ++roleIndex )
        {
            const TComponentHandle<SkeletalAnimatorComponent>& animator  = pSession->getRoleAnimator( roleIndex );
            const SkeletalAnimatorComponent*                   pAnimator = animator.isValid() ? manager.resolveComponent( animator ) : nullptr;
            const GameObject*                                  pObject   = pAnimator != nullptr ? &pAnimator->getOwner() : nullptr;
            outRoleObjects.push_back( pObject != nullptr ? pObject->getHandle() : GameObjectHandle{} );
        }
    }

    void PairedAnimationSystem::captureResumeBytes( uint32 sessionID, vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        const PairedAnimationSession*  pSession = findSession( sessionID );
        PairedAnimationSessionSnapshot snapshot;
        if ( pSession != nullptr && pSession->captureResumeSnapshot( snapshot ) )
            (void)snapshot.writeBytes( outBytes ); // 지면 비운 채다(이을 세션 없음)
    }

    PairedAnimationStartResult PairedAnimationSystem::resumeSession( GameObjectManager& manager, shared_ptr<const PairedAnimationDef> def, const vector<GameObjectHandle>& roleObjects,
                                                                     const vector<uint8>& resumeBytes, uint32& outSessionID )
    {
        outSessionID = 0;
        PairedAnimationSessionSnapshot snapshot;
        const bool                     bRolesFit = def != nullptr && roleObjects.size() == def->getRoles().size();
        if ( bRolesFit == false || PairedAnimationSessionSnapshot::readBytes( resumeBytes, snapshot ) != ReadResult::Read )
            return PairedAnimationStartResult::InvalidSnapshot;
        vector<PairedAnimationBinding> bindings;
        bindings.reserve( roleObjects.size() );
        for ( size_t roleIndex = 0; roleIndex < roleObjects.size(); ++roleIndex )
        {
            if ( roleObjects[roleIndex].isValid() == false )
                continue; // 시작할 때 바인딩 없던 역할
            GameObject*                pObject   = manager.resolveGameObject( roleObjects[roleIndex] );
            SkeletalAnimatorComponent* pAnimator = pObject != nullptr ? pObject->getComponent<SkeletalAnimatorComponent>() : nullptr;
            if ( pAnimator == nullptr )
                return PairedAnimationStartResult::ParticipantMissing;
            bindings.push_back( PairedAnimationBinding{ def->getRoles()[roleIndex]._name, TComponentHandle<SkeletalAnimatorComponent>( pAnimator ) } );
        }
        const PairedAnimationStartResult result = restoreSession( manager, std::move( def ), bindings, snapshot );
        if ( result == PairedAnimationStartResult::Started )
            outSessionID = snapshot._sessionID;
        return result;
    }

    const PairedAnimationSession* PairedAnimationSystem::findSession( uint32 sessionID ) const
    {
        const unique_ptr<PairedAnimationSession>* pFound =
            VectorUtil::findIf( _sessions, [sessionID]( const unique_ptr<PairedAnimationSession>& session )
        { return session->getID() == sessionID; } );
        return pFound != nullptr ? pFound->get() : nullptr;
    }

    bool PairedAnimationSystem::isParticipant( const TComponentHandle<SkeletalAnimatorComponent>& animator ) const
    {
        return ContainerUtil::containsIf( _sessions, [&animator]( const unique_ptr<PairedAnimationSession>& session )
        { return session->isPlaying() && session->hasParticipant( animator ); } );
    }
} // namespace sw
