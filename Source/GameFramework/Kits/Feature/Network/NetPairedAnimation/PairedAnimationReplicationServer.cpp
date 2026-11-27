#include "pch.h"

#include "GameFramework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"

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
        /** @brief 애니메이터를 가진 오브젝트의 번호(`NetObjectTableSubsystem`)입니다. 핸들이 풀리지 않거나 번호가 없으면 0 입니다. */
        NetObjectID findAnimatorNetID( GameObjectManager& manager, const TComponentHandle<SkeletalAnimatorComponent>& animator )
        {
            const SkeletalAnimatorComponent* pAnimator = manager.resolveComponent( animator );
            const GameObject*                pOwner    = pAnimator != nullptr ? pAnimator->getOwner() : nullptr;
            return pOwner != nullptr ? manager.getSubsystem<NetObjectTableSubsystem>().findID( *pOwner ) : NetObjectID{ 0 };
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
} // namespace sw

namespace sw
{
    bool PairedAnimationNetState::write( BitWriter& writer ) const
    {
        if ( _assetPath.empty() )
            return false;
        PairedAnimationSessionStateBody body;
        body._assetPath     = _assetPath;
        body._listRoleNetID = _listRoleNetID;
        if ( _snapshot.writeBytes( body._snapshotBytes ) == false )
            return false;
        return ReplicatedLayout::writeFull( body, writer ); // 상한(`MaxCount`)은 선언이 본다
    }

    bool PairedAnimationNetState::read( BitReader& reader, PairedAnimationNetState& outState )
    {
        outState = PairedAnimationNetState{};
        PairedAnimationSessionStateBody body;
        if ( ReplicatedLayout::readFull( reader, body, nullptr ) != LayoutReadResult::Ok || body._assetPath.empty() )
            return false;
        PairedAnimationNetState state{};
        if ( PairedAnimationSessionSnapshot::readBytes( body._snapshotBytes, state._snapshot ) != PairedAnimationSessionSnapshot::ReadResult::Success )
            return false;
        state._assetPath     = std::move( body._assetPath );
        state._listRoleNetID = std::move( body._listRoleNetID );
        outState             = std::move( state );
        return true;
    }
} // namespace sw

namespace sw
{
    PairedAnimationReplicationServer::PairedAnimationReplicationServer()
        : _listAnnouncedID{}
        , _listRefusedID{}
        , _listJoiningConnection{}
        , _stats{}
        , _writer{}
        , _pHost{ nullptr }
        , _pManager{ nullptr }
    {
    }

    void PairedAnimationReplicationServer::initialize( INetPeers* pHost, GameObjectManager* pManager )
    {
        _pHost    = pHost;
        _pManager = pManager;
        _listAnnouncedID.clear();
        _listRefusedID.clear();
        _listJoiningConnection.clear();
        _stats = PairedAnimationReplicationStats{};
        if ( pManager != nullptr )
            pManager->getSubsystem<NetObjectTableSubsystem>().captureSceneObjects( SceneIterationKey{} );
    }

    void PairedAnimationReplicationServer::onMessageDeliveryFailed( int32 connectionID, uint8 kind, uint64 key, NetDeliveryFailure reason )
    {
        (void)kind;
        ++_stats._deliveryFailedCount;
        SW_LOG_WARNING_ID( "PairedAnimationReplication.DeliveryFailed", "Paired animation session %# never reached connection %# (reason %#) - its participants were not ready there", key, connectionID, static_cast<int32>( reason ) );
    }

    void PairedAnimationReplicationServer::update()
    {
        if ( _pHost == nullptr || _pManager == nullptr )
            return;
        const PairedAnimationSystem* pSystem = PairedAnimationSystem::find( *_pManager );
        // 끝을 먼저 보낸다 — 같은 갱신에 새 세션이 같은 참가자를 쓰면 클라이언트가 옛 세션을 먼저 놓아야 한다.
        sendEnds( pSystem );
        if ( pSystem != nullptr )
        {
            sendToJoining( *pSystem );
            sendNewSessions( *pSystem );
        }
        _listJoiningConnection.clear();
    }

    NetHandleResult PairedAnimationReplicationServer::handleNetMessage( const NetMessageContext& context, BitReader& body )
    {
        (void)context;
        (void)body;
        return NetHandleResult::NotMine; // 종류 마스크가 0 이라 라우터가 넘기지 않는다
    }

    void PairedAnimationReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        _listJoiningConnection.push_back( connectionID );
    }

    void PairedAnimationReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        VectorUtil::removeFirst( _listJoiningConnection, connectionID );
    }

    bool PairedAnimationReplicationServer::makeSessionState( const PairedAnimationSession& session, PairedAnimationNetState& outState ) const
    {
        const PairedAnimationDef& def = session.getDef();
        if ( _pManager == nullptr )
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.PairedAnimationSessionNot", "Paired animation session %# is not replicated: the replication server was not initialized with a scene", session.getID() );
            return false;
        }
        if ( def.getSourcePath().empty() )
        {
            SW_LOG_ERROR_ID( "PairedAnimationReplication.PairedAnimationSessionNot2", "Paired animation session %# is not replicated: its asset was not loaded from an asset path, so clients cannot load the same asset", session.getID() );
            return false;
        }
        outState._assetPath = def.getSourcePath();
        outState._listRoleNetID.assign( def.getRoles().size(), NetObjectID{ 0 } );
        for ( uint32 roleIndex = 0; roleIndex < static_cast<uint32>( def.getRoles().size() ); ++roleIndex )
        {
            const TComponentHandle<SkeletalAnimatorComponent>& animator = session.getRoleAnimator( roleIndex );
            if ( animator.isValid() == false )
                continue; // 바인딩 없는 선택 역할
            const NetObjectID netID = findAnimatorNetID( *_pManager, animator );
            if ( netID == 0 )
            {
                SW_LOG_ERROR_ID( "PairedAnimationReplication.PairedAnimationSessionNot3", "Paired animation session %# is not replicated: role '%#' of '%#' is bound to an object without a net id (not a captured scene object and not a registered spawned object)", session.getID(),
                                 def.getRoles()[roleIndex]._name.c_str(), def.getSourcePath().c_str() );
                return false;
            }
            outState._listRoleNetID[roleIndex] = netID;
        }
        if ( session.captureSnapshot( outState._snapshot ) == false )
            return false; // 재생 중이 아니다 — 부르는 쪽이 재생 중인 세션만 넘긴다
        return true;
    }

    bool PairedAnimationReplicationServer::writeStateMessage( const PairedAnimationNetState& state )
    {
        BitWriter& writer = _writer.beginMessage<NetPairedAnimationMessage::Table, NetPairedAnimationMessage::SessionState>();
        writer.writeVarUint( state._snapshot._sessionID ); // 보류의 열쇠 — 상태를 다 읽지 않고 안다
        if ( state.write( writer ) )
            return true;
        SW_LOG_ERROR_ID( "PairedAnimationReplication.PairedAnimationSessionNot4", "Paired animation session %# is not replicated: path '%#' or %# roles exceed the message limits", state._snapshot._sessionID, state._assetPath.c_str(),
                         static_cast<uint32>( state._listRoleNetID.size() ) );
        return false;
    }

    void PairedAnimationReplicationServer::sendEnds( const PairedAnimationSystem* pSystem )
    {
        for ( size_t index = _listAnnouncedID.size(); index > 0; --index )
        {
            const uint32                  sessionID = _listAnnouncedID[index - 1];
            const PairedAnimationSession* pSession  = pSystem != nullptr ? pSystem->findSession( sessionID ) : nullptr;
            const bool                    bEnded    = pSession == nullptr || pSession->isPlaying() == false;
            if ( bEnded == false )
                continue;
            PairedAnimationSessionEndBody body;
            body._sessionID = sessionID;
            if ( _writer.writeMessage<NetPairedAnimationMessage::Table, NetPairedAnimationMessage::SessionEnd>( body ) )
                (void)_writer.broadcastMessage( *_pHost ); // 연결이 없으면 보낼 곳이 없다 — 늦게 들어온 쪽은 재생 중인 세션만 받는다
            ++_stats._endSentCount;
            SW_LOG_INFO_ID( "PairedAnimationReplication.ServerEnd", "%#", formatEventLine( "server", "end", sessionID, 0.0f ).c_str() );
            _listAnnouncedID.erase( _listAnnouncedID.begin() + static_cast<ptrdiff_t>( index - 1 ) );
        }
        // 복제하지 못한 세션은 끝나면 잊는다.
        for ( size_t index = _listRefusedID.size(); index > 0; --index )
        {
            const PairedAnimationSession* pSession = pSystem != nullptr ? pSystem->findSession( _listRefusedID[index - 1] ) : nullptr;
            const bool                    bEnded   = pSession == nullptr || pSession->isPlaying() == false;
            if ( bEnded )
                _listRefusedID.erase( _listRefusedID.begin() + static_cast<ptrdiff_t>( index - 1 ) );
        }
    }

    void PairedAnimationReplicationServer::sendNewSessions( const PairedAnimationSystem& system )
    {
        for ( uint32 index = 0; index < system.getSessionCount(); ++index )
        {
            const PairedAnimationSession& session  = system.getSessionAt( index );
            const bool                    bIsKnown = hasAnnounced( session.getID() ) || hasRefused( session.getID() );
            if ( session.isPlaying() == false || bIsKnown )
                continue;
            PairedAnimationNetState state{};
            const bool              bWritten = makeSessionState( session, state ) && writeStateMessage( state );
            if ( bWritten == false )
            {
                _listRefusedID.push_back( session.getID() );
                ++_stats._unreplicableCount;
                continue;
            }
            (void)_writer.broadcastMessage( *_pHost ); // 연결이 없어도 기록한다 — 나중에 들어온 쪽은 늦은 참가로 받는다
            ++_stats._stateSentCount;
            SW_LOG_INFO_ID( "PairedAnimationReplication.ServerStart", "%#", formatEventLine( "server", "start", session.getID(), state._snapshot._anchorTime ).c_str() );
            _listAnnouncedID.push_back( session.getID() );
        }
    }

    void PairedAnimationReplicationServer::sendToJoining( const PairedAnimationSystem& system )
    {
        if ( _listJoiningConnection.empty() )
            return;
        for ( const uint32 sessionID : _listAnnouncedID )
        {
            const PairedAnimationSession* pSession = system.findSession( sessionID );
            if ( pSession == nullptr || pSession->isPlaying() == false )
                continue;
            PairedAnimationNetState state{};
            if ( makeSessionState( *pSession, state ) == false || writeStateMessage( state ) == false )
                continue; // 처음에 복제한 세션이라 여기서 실패하지 않는다 — 실패하면 오류는 남겼다
            for ( const int32 connectionID : _listJoiningConnection )
            {
                if ( _writer.sendMessage( *_pHost, connectionID ) )
                {
                    ++_stats._stateSentCount;
                    SW_LOG_INFO_ID( "PairedAnimationReplication.ServerJoin", "%#", formatEventLine( "server", "join", sessionID, state._snapshot._anchorTime ).c_str() );
                }
                else
                    ++_stats._sendRejectedCount;
            }
        }
    }

    bool PairedAnimationReplicationServer::hasAnnounced( uint32 sessionID ) const
    {
        return VectorUtil::contains( _listAnnouncedID, sessionID );
    }

    bool PairedAnimationReplicationServer::hasRefused( uint32 sessionID ) const
    {
        return VectorUtil::contains( _listRefusedID, sessionID );
    }
} // namespace sw
