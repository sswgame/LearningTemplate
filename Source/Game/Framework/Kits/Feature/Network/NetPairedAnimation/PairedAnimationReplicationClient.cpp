#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 번호의 오브젝트에 있는 애니메이터입니다. 오브젝트나 애니메이터가 없으면 무효 핸들입니다. */
        TComponentHandle<SkeletalAnimatorComponent> findNetAnimator( GameObjectManager& manager, NetObjectID netID )
        {
            GameObject*                      pObject   = manager.getSubsystem<NetObjectTableSubsystem>().findObject( netID );
            const SkeletalAnimatorComponent* pAnimator = pObject != nullptr ? pObject->getComponent<SkeletalAnimatorComponent>() : nullptr;
            return pAnimator != nullptr ? TComponentHandle<SkeletalAnimatorComponent>( pAnimator ) : TComponentHandle<SkeletalAnimatorComponent>{};
        }

    } // namespace

    PairedAnimationReplicationClient::PairedAnimationReplicationClient()
        : _defLoad{}
        , _stats{}
        , _pManager{ nullptr }
    {
    }

    void PairedAnimationReplicationClient::initialize( INetPeers*, GameObjectManager* pManager, const SceneIterationKey& key )
    {
        _pManager = pManager;
        _stats    = PairedAnimationReplicationStats{};
        _defLoad.reset();
        if ( pManager != nullptr )
            pManager->getSubsystem<NetObjectTableSubsystem>().captureGameObjects( key );
    }

    PairedAnimationStartResult PairedAnimationReplicationClient::applyState( const PairedAnimationNetState& state )
    {
        if ( _pManager == nullptr )
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession2", "Replicated paired animation session %# rejected: the replication client was not initialized with a scene", state._snapshot._sessionID );
            ++_stats._rejectedCount;
            return PairedAnimationStartResult::ParticipantMissing;
        }
        // 경로는 서버가 정한다 — 이 씬의 미리 읽기에 없을 수 있어 게임 스레드에서 읽지 않고 워커에 맡긴다. 읽는 동안 메시지는 라우터가 보류한다.
        if ( _defLoad.isLoading() )
            return PairedAnimationStartResult::ParticipantNotReady;
        // 준비된 핸들은 새로 묻는다(다시 읽힌 에셋이면 새 판을 받는다). 진 핸들은 다시 요청하지 않고 거절한다 — 아니면 보류된 메시지가 매번 다시 읽는다.
        const bool bReadFailed = _defLoad.hasFailed() && _defLoad.getPath() == state._assetPath;
        if ( bReadFailed == false )
            _defLoad = SharedAssetCache<PairedAnimationDef>::request( state._assetPath );
        if ( _defLoad.isLoading() )
            return PairedAnimationStartResult::ParticipantNotReady;
        const shared_ptr<const PairedAnimationDef> def = _defLoad.get();
        if ( def == nullptr )
        {
            _defLoad.reset(); // 다음 메시지는 다시 읽어 본다
            SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession3", "Replicated paired animation session %# rejected: asset '%#' could not be loaded", state._snapshot._sessionID, state._assetPath.c_str() );
            ++_stats._rejectedCount;
            return PairedAnimationStartResult::AssetNotLoaded;
        }
        if ( state._listRoleNetID.size() != def->getRoles().size() )
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession4", "Replicated paired animation session %# rejected: %# roles received but '%#' has %#", state._snapshot._sessionID,
                             static_cast<uint32>( state._listRoleNetID.size() ), state._assetPath.c_str(), static_cast<uint32>( def->getRoles().size() ) );
            ++_stats._rejectedCount;
            return PairedAnimationStartResult::InvalidSnapshot;
        }
        vector<PairedAnimationBinding> listBinding;
        for ( uint32 roleIndex = 0; roleIndex < static_cast<uint32>( state._listRoleNetID.size() ); ++roleIndex )
        {
            const NetObjectID netID = state._listRoleNetID[roleIndex];
            if ( netID == 0 )
                continue; // 서버에서도 바인딩 없는 선택 역할
            const TComponentHandle<SkeletalAnimatorComponent> animator = findNetAnimator( *_pManager, netID );
            if ( animator.isValid() == false )
            {
                SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession5", "Replicated paired animation session %# rejected: role '%#' names net object %# but no animated object here has that id", state._snapshot._sessionID,
                                 def->getRoles()[roleIndex]._name.c_str(), netID );
                ++_stats._rejectedCount;
                return PairedAnimationStartResult::ParticipantMissing;
            }
            listBinding.push_back( PairedAnimationBinding{ def->getRoles()[roleIndex]._name, animator } );
        }

        PairedAnimationSystem&        system   = PairedAnimationSystem::getOrCreate( *_pManager );
        const PairedAnimationSession* pPlaying = system.findSession( state._snapshot._sessionID );
        if ( pPlaying != nullptr && pPlaying->isPlaying() )
            system.abortSession( *_pManager, state._snapshot._sessionID ); // 서버 상태가 기준이다 — 보정 · 롤백은 옛 세션을 놓고 다시 받는다
        const PairedAnimationStartResult result = system.restoreSession( *_pManager, def, listBinding, state._snapshot );
        if ( result == PairedAnimationStartResult::Started )
        {
            ++_stats._appliedCount;
            SW_LOG_INFO_ID( "PairedAnimationReplication.ClientRestore", "%#", NetPairedAnimationMessage::formatEventLine( state._snapshot._sessionID, state._snapshot._anchorTime, state.measureRoleDistance( *_pManager ) ).c_str() );
        }
        else if ( result != PairedAnimationStartResult::ParticipantNotReady ) // 클립을 읽는 중이면 정상 거절 — 라우터가 보류했다가 다시 준다
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession6", "Replicated paired animation session %# of '%#' was not restored (result %#)", state._snapshot._sessionID, state._assetPath.c_str(), static_cast<uint32>( result ) );
            ++_stats._rejectedCount;
        }
        return result;
    }

    NetHandleResult PairedAnimationReplicationClient::receive( NetMessageKey<NetPairedAnimationSessionEndMessage>, const NetMessageContext& /*context*/, const PairedAnimationSessionEndBody& body )
    {
        if ( _pManager == nullptr )
            return NetHandleResult::Handled; // 시작하지 않은 클라이언트 — 받을 씬이 없다
        const uint32                  sessionID = body._sessionID;
        PairedAnimationSystem*        pSystem   = PairedAnimationSystem::find( *_pManager );
        const PairedAnimationSession* pSession  = pSystem != nullptr ? pSystem->findSession( sessionID ) : nullptr;
        if ( pSession != nullptr && pSession->isPlaying() )
        {
            pSystem->abortSession( *_pManager, sessionID );
            ++_stats._endAppliedCount;
        }
        // 클라이언트 쪽 세션이 먼저 끝났어도(같은 시계로 따라 돈다) 끝 메시지를 받은 것은 남긴다.
        SW_LOG_INFO_ID( "PairedAnimationReplication.ClientEnd", "%#", NetPairedAnimationMessage::formatEventLine( sessionID, 0.0f, 0.0f ).c_str() );
        return NetHandleResult::Handled;
    }

    NetHandleResult PairedAnimationReplicationClient::receive( NetMessageKey<NetPairedAnimationSessionStateMessage>, const NetMessageContext& /*context*/, const PairedAnimationSessionStateBody& body )
    {
        if ( _pManager == nullptr )
            return NetHandleResult::Handled; // 시작하지 않은 클라이언트 — 받을 씬이 없다
        PairedAnimationNetState state{};
        if ( PairedAnimationNetState::tryFromBody( body, state ) == false )
            return NetHandleResult::Malformed;
        // 거절은 applyState 가 오류로 남기고 셌다.
        return applyState( state ) == PairedAnimationStartResult::ParticipantNotReady ? NetHandleResult::NotReady : NetHandleResult::Handled;
    }
} // namespace sw
