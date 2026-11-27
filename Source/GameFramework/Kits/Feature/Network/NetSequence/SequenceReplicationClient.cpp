#include "pch.h"

#include "GameFramework/Kits/Feature/Network/NetSequence/SequenceReplicationClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Network/Connection/NetEndpoint.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Sequencer/SequencePlayerComponent.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        /** @brief @p director 오브젝트의 시퀀스 플레이어입니다. 오브젝트나 플레이어가 없으면 nullptr 입니다. */
        SequencePlayerComponent* findDirectorPlayer( GameObjectManager& manager, const GameObjectHandle& director )
        {
            GameObject* pDirector = manager.resolveGameObject( director );
            return pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
        }
    } // namespace

    SequenceReplicationClient::SequenceReplicationClient()
        : _listPlay{}
        , _stats{}
        , _writer{}
        , _pHost{ nullptr }
        , _pManager{ nullptr }
    {
    }

    void SequenceReplicationClient::initialize( INetPeers* pHost, GameObjectManager* pManager )
    {
        _pHost    = pHost;
        _pManager = pManager;
        _stats    = SequenceReplicationStats{};
        _listPlay.clear();
        if ( pManager != nullptr )
            pManager->getSubsystem<NetObjectTableSubsystem>().captureSceneObjects( SceneIterationKey{} );
    }

    void SequenceReplicationClient::update()
    {
        if ( _pHost == nullptr || _pManager == nullptr )
            return;
        for ( Play& play : _listPlay )
        {
            if ( play._audience != SequenceTriggerAudience::Activator || play._bSkipRequested == SW_TRUE )
                continue;
            const SequencePlayerComponent* pPlayer = findDirectorPlayer( *_pManager, play._director );
            if ( pPlayer != nullptr && pPlayer->isPlaying() )
                continue;
            // 서버의 끝보다 먼저 끝났다 — 로컬 건너뛰기(`Cutscene.Skip`)다(제 속도로 끝났으면 서버도 곧 끝나 요청은 무해하다). 서버가 소유 연결로 검증한다.
            SequenceNetSkipRequestBody body;
            body._playID = play._playID;
            if ( _writer.writeMessage<NetSequenceMessage::Table, NetSequenceMessage::SkipRequest>( body ) && _writer.sendMessage( *_pHost, 0 ) )
                ++_stats._skipRequestCount;
            play._bSkipRequested = SW_TRUE;
        }
    }

    void SequenceReplicationClient::onWorldOpened( uint32 generation )
    {
        (void)generation;
        _listPlay.clear();
    }

    NetHandleResult SequenceReplicationClient::receive( NetSequenceMessage::Start, const NetMessageContext& context, const SequenceNetStartBody& body )
    {
        (void)context;
        if ( _pManager == nullptr )
            return NetHandleResult::Handled; // 시작하지 않은 클라이언트 — 받을 씬이 없다
        const NetObjectTableSubsystem& table      = _pManager->getSubsystem<NetObjectTableSubsystem>();
        GameObject*                    pDirector  = table.findObject( body._director );
        const GameObject*              pActivator = table.findObject( body._activator );
        SequencePlayerComponent*       pPlayer    = pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
        const SequenceTriggerAudience  audience   = static_cast<SequenceTriggerAudience>( body._audience );
        if ( pPlayer == nullptr )
        {
            SW_LOG_ERROR_ID( "SequenceReplication.StartNoPlayer", "Replicated sequence play %# rejected: net object %# is not an object with a SequencePlayerComponent here", body._playID, body._director );
            ++_stats._startRejectedCount;
            return NetHandleResult::Handled;
        }
        if ( audience == SequenceTriggerAudience::Activator )
        {
            // 서버가 그 폰을 가진 연결에만 보낸다 — 이 월드의 로컬 폰이 아니면 서버 · 번호표가 어긋난 것이다(다른 플레이어의 컷씬을 틀지 않는다).
            const PawnComponent* pPawn  = pActivator != nullptr ? pActivator->getComponent<PawnComponent>() : nullptr;
            const bool           bLocal = pPawn != nullptr && ControlSystem::isLocallyControlled( *_pManager, *pPawn );
            if ( bLocal == false )
            {
                SW_LOG_ERROR_ID( "SequenceReplication.StartNotLocalActivator", "Replicated sequence play %# rejected: it plays only for its activator but net object %# is not this client's locally controlled pawn",
                                 body._playID, body._activator );
                ++_stats._startRejectedCount;
                return NetHandleResult::Handled;
            }
        }
        // 같은 디렉터의 옛 재생은 서버가 끝을 먼저 보냈다 — 번호가 같으면 늦은 참가의 다시 보냄이라 바꾼다.
        VectorUtil::removeIf( _listPlay, [&body]( const Play& play )
        { return play._playID == body._playID; } );
        pPlayer->playFromFrame( static_cast<int32>( body._frame ) );
        if ( pPlayer->isPlaying() == false )
        {
            ++_stats._startRejectedCount; // 데이터 결함 — 플레이어가 오류를 남겼다
            return NetHandleResult::Handled;
        }
        _listPlay.push_back( Play{ body._playID, pDirector->getHandle(), audience, SW_FALSE } );
        ++_stats._startAppliedCount;
        pPlayer->advance( _pManager->getSubsystem<SceneNetLinkSubsystem>().computeSecondsSince( body._serverTick ) ); // 오는 동안 흐른 만큼 따라잡는다
        return NetHandleResult::Handled;
    }

    NetHandleResult SequenceReplicationClient::receive( NetSequenceMessage::End, const NetMessageContext& context, const SequenceNetEndBody& body )
    {
        (void)context;
        if ( _pManager == nullptr )
            return NetHandleResult::Handled;
        for ( size_t index = 0; index < _listPlay.size(); ++index )
        {
            if ( _listPlay[index]._playID != body._playID )
                continue;
            SequencePlayerComponent* pPlayer = findDirectorPlayer( *_pManager, _listPlay[index]._director );
            if ( pPlayer != nullptr && pPlayer->skipToEnd() )
                ++_stats._endAppliedCount; // 서버가 먼저 끝냈다(건너뛰기 · 멈춤) — 끝 상태로 점프한다
            _listPlay.erase( _listPlay.begin() + static_cast<ptrdiff_t>( index ) );
            break;
        }
        return NetHandleResult::Handled; // 모르는 번호(이 연결 전의 재생 · 거절한 시작)는 할 일이 없다
    }
} // namespace sw
