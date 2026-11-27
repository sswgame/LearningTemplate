#include "pch.h"

#include "GameFramework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Network/Connection/NetEndpoint.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Character/CharacterDataCache.h"
#include "Engine/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/Serialization/Layout/ReplicatedLayout.h"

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

        /**
         * @brief 두 프로세스 확인이 로그를 맞대는 사건 줄입니다: `[PairedAnimationNet] side=<server|client> event=<start|join|end|restore> session=<번호> anchor=<앵커 시각 초>`.
         * @details 줄 형식의 정본은 이 함수다. `start` 는 서버가 새 세션을 모두에게 보냈고, `join` 은 늦게 붙은 연결에 재생 중인 세션을
         *          보냈고, `end` 는 끝 메시지(서버가 보냈다 · 클라이언트가 받았다), `restore` 는 클라이언트가 상태를 이어 받았다. 끝 줄의 앵커 시각은 뜻이 없어 0 이다.
         */
        // 배포본은 Info 줄을 버려(SW_LOG_DISCARDED — 인자는 평가되지 않는 sizeof 안) 이 함수를 부르는 곳이 없다.
        [[maybe_unused]] string formatEventLine( const utf8* pSide, const utf8* pEvent, uint32 sessionID, float32 anchorTime )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "[PairedAnimationNet] side=%# event=%# session=%# anchor=%#", pSide, pEvent, sessionID, anchorTime );
            return string( text.c_str(), text.size() );
        }
    } // namespace

    PairedAnimationReplicationClient::PairedAnimationReplicationClient()
        : _stats{}
        , _pManager{ nullptr }
    {
    }

    void PairedAnimationReplicationClient::initialize( GameObjectManager* pManager )
    {
        _pManager = pManager;
        _stats    = PairedAnimationReplicationStats{};
        if ( pManager != nullptr )
            pManager->getSubsystem<NetObjectTableSubsystem>().captureSceneObjects( SceneIterationKey{} );
    }

    PairedAnimationStartResult PairedAnimationReplicationClient::applyState( const PairedAnimationNetState& state )
    {
        if ( _pManager == nullptr )
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession2", "Replicated paired animation session %# rejected: the replication client was not initialized with a scene", state._snapshot._sessionID );
            ++_stats._rejectedCount;
            return PairedAnimationStartResult::ParticipantMissing;
        }
        const shared_ptr<const PairedAnimationDef> def = SharedAssetCache<PairedAnimationDef>::acquire( state._assetPath ).snapshot();
        if ( def == nullptr )
        {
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
            SW_LOG_INFO_ID( "PairedAnimationReplication.ClientRestore", "%#", formatEventLine( "client", "restore", state._snapshot._sessionID, state._snapshot._anchorTime ).c_str() );
        }
        else if ( result != PairedAnimationStartResult::ParticipantNotReady ) // 클립을 읽는 중이면 정상 거절 — 라우터가 보류했다가 다시 준다
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.ReplicatedPairedAnimationSession6", "Replicated paired animation session %# of '%#' was not restored (result %#)", state._snapshot._sessionID, state._assetPath.c_str(), static_cast<uint32>( result ) );
            ++_stats._rejectedCount;
        }
        return result;
    }

    uint64 PairedAnimationReplicationClient::readHoldKey( NetPairedAnimationMessage::SessionState, BitReader& body ) const
    {
        return body.readVarUint32();
    }

    uint64 PairedAnimationReplicationClient::readHoldKey( NetPairedAnimationMessage::SessionEnd, BitReader& body ) const
    {
        PairedAnimationSessionEndBody end;
        return NetPairedAnimationMessage::SessionEnd::readBody( body, end ) ? end._sessionID : 0u; // 깨진 본문은 처리기가 거른다
    }

    NetHandleResult PairedAnimationReplicationClient::receive( NetPairedAnimationMessage::SessionEnd, const NetMessageContext& context, const PairedAnimationSessionEndBody& body )
    {
        (void)context;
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
        SW_LOG_INFO_ID( "PairedAnimationReplication.ClientEnd", "%#", formatEventLine( "client", "end", sessionID, 0.0f ).c_str() );
        return NetHandleResult::Handled;
    }

    NetHandleResult PairedAnimationReplicationClient::receive( NetPairedAnimationMessage::SessionState, const NetMessageContext& context, BitReader& body )
    {
        (void)context;
        if ( _pManager == nullptr )
            return NetHandleResult::Handled; // 시작하지 않은 클라이언트 — 받을 씬이 없다
        (void)body.readVarUint32();          // 보류의 열쇠 — 상태 안의 세션 번호가 원본이다
        PairedAnimationNetState state{};
        if ( PairedAnimationNetState::read( body, state ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        // 거절은 applyState 가 오류로 남기고 셌다.
        return applyState( state ) == PairedAnimationStartResult::ParticipantNotReady ? NetHandleResult::NotReady : NetHandleResult::Handled;
    }
} // namespace sw
