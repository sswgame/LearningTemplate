#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Character/CharacterDataCache.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 애니메이터를 가진 오브젝트의 번호(`NetObjectTableSubsystem`)입니다. 핸들이 풀리지 않거나 번호가 없으면 0 입니다. */
        NetObjectID findAnimatorNetID( GameObjectManager& manager, const TComponentHandle<SkeletalAnimatorComponent>& animator )
        {
            const SkeletalAnimatorComponent* pAnimator = manager.resolveComponent( animator );
            const GameObject*                pOwner    = pAnimator != nullptr ? &pAnimator->getOwner() : nullptr;
            return pOwner != nullptr ? manager.getSubsystem<NetObjectTableSubsystem>().findID( *pOwner ) : NetObjectID{ 0 };
        }

    } // namespace

    string NetPairedAnimationMessage::formatEventLine( uint32 sessionID, float32 anchorTime, float32 roleDistance )
    {
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "{\"%#\":%#,\"%#\":%#,\"%#\":%#}", PairedAnimationEventLineKey::kSession, sessionID, PairedAnimationEventLineKey::kAnchor, anchorTime, PairedAnimationEventLineKey::kDistance, roleDistance );
        return string( text.c_str(), text.size() );
    }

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
        if ( PairedAnimationSessionSnapshot::readBytes( body._snapshotBytes, state._snapshot ) != ReadResult::Read )
            return false;
        state._assetPath     = std::move( body._assetPath );
        state._listRoleNetID = std::move( body._listRoleNetID );
        outState             = std::move( state );
        return true;
    }

    float32 PairedAnimationNetState::measureRoleDistance( GameObjectManager& manager ) const
    {
        const NetObjectTableSubsystem& table  = manager.getSubsystem<NetObjectTableSubsystem>();
        const SceneComponent*          pFirst = nullptr;
        for ( const NetObjectID netID : _listRoleNetID )
        {
            const GameObject*     pObject = table.findObject( netID );
            const SceneComponent* pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot == nullptr )
                continue;
            if ( pFirst != nullptr )
                return float3::getDistance( pRoot->getWorldPosition(), pFirst->getWorldPosition() );
            pFirst = pRoot;
        }
        return 0.0f;
    }

    static_assert( NetPairedAnimationMessage::Table::kWorldScoped, "late join rides world enter/leave and the router drops old-world messages by the world generation byte - the table must be world scoped" );

    PairedAnimationReplicationServer::PairedAnimationReplicationServer()
        : _liveSession{}
        , _listRefusedID{}
        , _stats{}
        , _writer{}
        , _pHost{ nullptr }
        , _pManager{ nullptr }
    {
    }

    void PairedAnimationReplicationServer::initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key )
    {
        _pHost    = pHost;
        _pManager = pManager;
        _liveSession.reset();
        _listRefusedID.clear();
        _stats = PairedAnimationReplicationStats{};
        if ( pManager != nullptr )
            pManager->getSubsystem<NetObjectTableSubsystem>().captureGameObjects( key );
    }

    void PairedAnimationReplicationServer::onMessageDeliveryFailed( int32 connectionID, uint8 /*kind*/, uint64 key, NetDeliveryFailure reason )
    {
        ++_stats._deliveryFailedCount;
        SW_LOG_WARNING_ID( "PairedAnimationReplication.DeliveryFailed", "Paired animation session %# never reached connection %# (reason %#) - its participants were not ready there", key, connectionID, static_cast<int32>( reason ) );
    }

    void PairedAnimationReplicationServer::update()
    {
        if ( _pHost == nullptr || _pManager == nullptr )
            return;
        const PairedAnimationSystem* pSystem = PairedAnimationSystem::find( *_pManager );
        removeEndedRefused( pSystem );
        const NetLateJoinSendCount joined = _liveSession.update(
            _writer, *_pHost,
            [pSystem]( uint32 sessionID )
        {
            const PairedAnimationSession* pSession = pSystem != nullptr ? pSystem->findSession( sessionID ) : nullptr;
            return pSession != nullptr && pSession->isPlaying();
        },
            [this]( uint32 sessionID )
        { sendEnd( sessionID ); },
            [this, pSystem]( uint32 sessionID )
        { return writeJoinState( pSystem, sessionID ); },
            [this, pSystem]()
        {
            if ( pSystem != nullptr )
                sendNewSessions( *pSystem );
        } );
        _stats._stateSentCount += joined._sentCount;
        _stats._sendRejectedCount += joined._rejectedCount;
    }

    NetHandleResult PairedAnimationReplicationServer::handleNetMessage( const NetMessageContext& /*context*/, BitReader& /*body*/ )
    {
        return NetHandleResult::NotMine; // 종류 마스크가 0 이라 라우터가 넘기지 않는다
    }

    void PairedAnimationReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        _liveSession.onPeerEnteredWorld( connectionID );
    }

    void PairedAnimationReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        _liveSession.onPeerLeftWorld( connectionID );
    }

    bool PairedAnimationReplicationServer::tryMakeSessionState( const PairedAnimationSession& session, PairedAnimationNetState& outState ) const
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

    void PairedAnimationReplicationServer::sendEnd( uint32 sessionID )
    {
        PairedAnimationSessionEndBody body;
        body._sessionID = sessionID;
        if ( _writer.writeMessage<NetPairedAnimationMessage::Table, NetPairedAnimationMessage::SessionEnd>( body ) )
            (void)_writer.send( *_pHost, NetSendTarget::all() ); // 연결이 없으면 보낼 곳이 없다. 늦게 들어온 쪽은 재생 중인 세션만 받는다
        ++_stats._endSentCount;
        SW_LOG_INFO_ID( "PairedAnimationReplication.ServerEnd", "%#", NetPairedAnimationMessage::formatEventLine( sessionID, 0.0f, 0.0f ).c_str() );
    }

    void PairedAnimationReplicationServer::removeEndedRefused( const PairedAnimationSystem* pSystem )
    {
        (void)VectorUtil::removeIf( _listRefusedID, [pSystem]( uint32 sessionID )
        {
            const PairedAnimationSession* pSession = pSystem != nullptr ? pSystem->findSession( sessionID ) : nullptr;
            return pSession == nullptr || pSession->isPlaying() == false;
        } );
    }

    void PairedAnimationReplicationServer::sendNewSessions( const PairedAnimationSystem& system )
    {
        for ( uint32 index = 0; index < system.getSessionCount(); ++index )
        {
            const PairedAnimationSession& session  = system.getSessionAt( index );
            const bool                    bIsKnown = VectorUtil::contains( _liveSession.getItems(), session.getID() ) || VectorUtil::contains( _listRefusedID, session.getID() );
            if ( session.isPlaying() == false || bIsKnown )
                continue;
            PairedAnimationNetState state{};
            const bool              bWritten = tryMakeSessionState( session, state ) && writeStateMessage( state );
            if ( bWritten == false )
            {
                _listRefusedID.push_back( session.getID() );
                ++_stats._unreplicableCount;
                continue;
            }
            (void)_writer.send( *_pHost, NetSendTarget::all() ); // 연결이 없어도 기록한다 — 나중에 들어온 쪽은 늦은 참가로 받는다
            ++_stats._stateSentCount;
            SW_LOG_INFO_ID( "PairedAnimationReplication.ServerStart", "%#", NetPairedAnimationMessage::formatEventLine( session.getID(), state._snapshot._anchorTime, state.measureRoleDistance( *_pManager ) ).c_str() );
            _liveSession.add( session.getID() );
        }
    }

    bool PairedAnimationReplicationServer::writeJoinState( const PairedAnimationSystem* pSystem, uint32 sessionID )
    {
        const PairedAnimationSession* pSession = pSystem != nullptr ? pSystem->findSession( sessionID ) : nullptr;
        if ( pSession == nullptr || pSession->isPlaying() == false )
            return false;
        PairedAnimationNetState state{};
        if ( tryMakeSessionState( *pSession, state ) == false || writeStateMessage( state ) == false )
            return false; // 처음에 복제한 세션이라 여기서 실패하지 않는다. 실패하면 오류는 남겼다
        SW_LOG_INFO_ID( "PairedAnimationReplication.ServerJoin", "%#", NetPairedAnimationMessage::formatEventLine( sessionID, state._snapshot._anchorTime, state.measureRoleDistance( *_pManager ) ).c_str() );
        return true;
    }
} // namespace sw
