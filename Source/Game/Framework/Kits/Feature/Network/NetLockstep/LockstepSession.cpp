#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/LockstepSession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/NetConnectionState.h"

namespace sw
{
    bool NetLockstepDuelLink::attach( INetMessageHandler& handler )
    {
        close();
        NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession == nullptr || pNetSession->isActive() == false )
            return true; // 혼자 하는 판이다
        _subscription = pNetSession->getRouter().registerHandler( &handler );
        if ( _subscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "NetLockstep.HandlerTaken", "[NetLockstep] the message range is taken by another handler - the network match cannot start" );
            return false;
        }
        _pNetSession = pNetSession;
        _localPlayer = pNetSession->getRole() == NetSessionRole::Server ? 0 : 1; // 세션의 번호 규칙: 서버 0, 클라이언트는 연결 id + 1(첫 연결은 0)
        return true;
    }

    void NetLockstepDuelLink::close()
    {
        _subscription.reset(); // 세션 상태는 다음 `initialize` 가 비운다
        _pNetSession = nullptr;
        _localPlayer = 0;
        _bPeerJoined = false;
    }

    INetPeers& NetLockstepDuelLink::getPeers() const
    {
        return _pNetSession->getPeers();
    }

    uint32 NetLockstepDuelLink::getWorldGeneration() const
    {
        return _pNetSession->getRouter().getWorldGeneration();
    }

    bool NetLockstepDuelLink::isPeerInWorld( uint32 matchID ) const
    {
        if ( _pNetSession == nullptr )
            return false;
        const INetPeers& peers = _pNetSession->getPeers();
        if ( peers.isServer() )
            return peers.getInWorldCount() > 0;
        // 서버가 다음 씬을 열면 세대가 달라진다 — 그 뒤의 입력은 지난 판의 것이라 서버가 받지 않는다.
        return peers.getConnectedCount() > 0 && peers.isInWorld( 0 ) && peers.getWorldGeneration() == matchID;
    }

    bool NetLockstepDuelLink::updatePeerLost( uint32 matchID, bool bFault )
    {
        const bool bInWorld  = isAttached() && isPeerInWorld( matchID );
        const bool bPeerLeft = _bPeerJoined && bInWorld == false;
        _bPeerJoined         = _bPeerJoined || bInWorld;
        return isAttached() == false || bPeerLeft || bFault; // 넷 세션이 닫히면 라우터가 구독을 푼다
    }

    LockstepSession::LockstepSession()
        : _listTickInput{}
        , _listTickChecksum{}
        , _listNextInputTick{}
        , _listLeaveTick{}
        , _pHost{ nullptr }
        , _playerCount{ 0 }
        , _localPlayer{ 0 }
        , _inputDelay{ 0 }
        , _matchID{ 0 }
        , _currentTick{ 0 }
        , _desyncTick{ 0 }
        , _bDesynced{ SW_FALSE }
        , _bMatchFollowsWorld{ SW_FALSE }
        , _reserved{ 0 }
        , _messageWriter{}
    {
    }

    bool LockstepSession::initialize( INetPeers* pHost, int32 playerCount, int32 localPlayer, const LockstepDesc& settings )
    {
        // 실패하면 시작하지 않은 세션(플레이어 0명)으로 남긴다. 값을 범위 안으로 맞춰 돌지 않는다.
        // 설정 칸의 범위는 `LockstepDesc` 의 `PROPERTY( Min · Max )` 가 원본이고, 여기서는 칸 사이의 관계(내 번호 < 플레이어 수)만 따로 본다.
        _pHost       = nullptr;
        _playerCount = 0;
        _listNextInputTick.clear();
        _listLeaveTick.clear();
        if ( NetLockstepMessage::isValidPlayerSetup( playerCount, localPlayer ) == false )
        {
            SW_LOG_ERROR_ID( "Lockstep.RefusedToStart", "LockstepSession: refused to start - players %#, local player %#", playerCount, localPlayer );
            return false;
        }
        if ( ConfigRangeUtil::validateRanges( settings, "LockstepSession" ) == false )
            return false;
        _pHost              = pHost;
        _playerCount        = playerCount;
        _localPlayer        = localPlayer;
        _inputDelay         = settings._inputDelay;
        _matchID            = settings._matchID;
        _bMatchFollowsWorld = settings._bMatchFollowsWorld ? SW_TRUE : SW_FALSE;
        _listTickInput.initialize( static_cast<int32>( kInputWindow ) );
        _listTickChecksum.initialize( static_cast<int32>( 2 * kChecksumWindow ) );
        _listNextInputTick.assign( static_cast<size_t>( _playerCount ), 0u );
        _listLeaveTick.assign( static_cast<size_t>( _playerCount ), kNoLeaveTick );
        _currentTick = 0;
        _desyncTick  = 0;
        _bDesynced   = SW_FALSE;
        // 처음 지연 틱은 모두 빈 입력이다. 그동안 첫 입력이 망을 건넌다.
        const vector<uint8> listEmpty;
        for ( uint32 tick = 0; tick < static_cast<uint32>( _inputDelay ); ++tick )
        {
            for ( int32 player = 0; player < _playerCount; ++player )
            {
                (void)storeInput( player, tick, listEmpty );
            }
        }
        return true;
    }

    uint32 LockstepSession::getLeaveTick( int32 player ) const
    {
        if ( VectorUtil::isValidIndex( _listLeaveTick, player ) == false )
            return kNoLeaveTick;
        return _listLeaveTick[static_cast<size_t>( player )];
    }

    bool LockstepSession::storeInput( int32 player, uint32 tick, const vector<uint8>& listInput )
    {
        if ( player < 0 || player >= _playerCount )
            return false;
        // 신뢰 순서 채널이라 플레이어별로 빈틈없이 온다. 다음 틱이 아닌 입력(겹친 입력, 먼 틱의 입력)은 버린다.
        // 이탈한 뒤의 틱도 버린다. 모두가 그 틱을 빈 입력으로 처리하기 때문이다.
        const bool bInWindow    = _currentTick <= tick && tick - _currentTick < kInputWindow;
        const bool bRejectInput = tick != _listNextInputTick[static_cast<size_t>( player )] || isPresentAt( player, tick ) == false || bInWindow == false;
        if ( bRejectInput )
            return false;
        TickInput* pTickInput = _listTickInput.find( tick );
        if ( pTickInput == nullptr )
        {
            // 그 틱에 처음 온 입력이다. 슬롯의 이전 값(지난 바퀴에 꺼낸 틱)을 비운다.
            pTickInput = &_listTickInput.claim( tick );
            pTickInput->_listInput.assign( static_cast<size_t>( _playerCount ), vector<uint8>{} );
            pTickInput->_listHas.assign( static_cast<size_t>( _playerCount ), SW_FALSE );
        }
        pTickInput->_listInput[static_cast<size_t>( player )] = listInput;
        pTickInput->_listHas[static_cast<size_t>( player )]   = SW_TRUE;
        ++_listNextInputTick[static_cast<size_t>( player )];
        return true;
    }

    bool LockstepSession::isWaitingForFirstInput() const
    {
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            if ( player != _localPlayer && _listNextInputTick[static_cast<size_t>( player )] != static_cast<uint32>( _inputDelay ) )
                return false;
        }
        return true;
    }

    void LockstepSession::resendInputs( int32 player, int32 connectionID )
    {
        if ( _pHost == nullptr )
            return;
        for ( uint32 tick = static_cast<uint32>( _inputDelay ); tick < _listNextInputTick[static_cast<size_t>( player )]; ++tick )
        {
            const TickInput* pTickInput = _listTickInput.find( tick );
            if ( pTickInput == nullptr || pTickInput->_listHas[static_cast<size_t>( player )] == SW_FALSE )
                continue; // 이미 진행한 틱이다
            LockstepInputBody body;
            body._matchID = _matchID;
            body._player  = player;
            body._tick    = tick;
            body._input   = pTickInput->_listInput[static_cast<size_t>( player )];
            if ( _messageWriter.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( body ) == false )
                continue; // 받을 때 길이를 봤다 — 여기서 넘치지 않는다
            if ( connectionID == constant::invalid_index::kInt32 )
                (void)_messageWriter.send( *_pHost, NetSendTarget::peers() );
            else
                (void)_messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ) ); // 닫히는 중이면 보낼 곳이 없다
        }
    }

    void LockstepSession::onWorldOpened( uint32 generation )
    {
        const bool bChangeMatch = isStarted() && _bMatchFollowsWorld != SW_FALSE && generation != _matchID && isWaitingForFirstInput();
        if ( bChangeMatch == false )
            return;
        _matchID = generation;
        resendInputs( _localPlayer, constant::invalid_index::kInt32 ); // 옛 번호로 낸 것은 서버가 버렸다
    }

    bool LockstepSession::submitLocalInput( const vector<uint8>& listInput )
    {
        if ( isStarted() == false )
            return false;
        if ( static_cast<int32>( listInput.size() ) > NetLockstepMessage::kMaxInputBytes )
        {
            SW_LOG_ERROR_ID( "Lockstep.InputTooLarge", "Lockstep input of %# bytes exceeds the limit of %# bytes - not scheduled", listInput.size(), NetLockstepMessage::kMaxInputBytes );
            return false;
        }
        const uint32 tick = _listNextInputTick[static_cast<size_t>( _localPlayer )];
        if ( tick > _currentTick + kMaxInputLead || storeInput( _localPlayer, tick, listInput ) == false )
            return false;
        LockstepInputBody body;
        body._matchID = _matchID;
        body._player  = _localPlayer;
        body._tick    = tick;
        body._input   = listInput;
        if ( _pHost != nullptr && _messageWriter.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( body ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::peers() );
        return true;
    }

    bool LockstepSession::tryAdvance( vector<vector<uint8>>& outListInput )
    {
        if ( isStarted() == false )
            return false;
        TickInput* pTickInput = _listTickInput.find( _currentTick );
        bool       bReady     = true;
        for ( int32 player = 0; player < _playerCount && bReady; ++player )
        {
            const bool bHas = pTickInput != nullptr && pTickInput->_listHas[static_cast<size_t>( player )] != SW_FALSE;
            bReady          = bHas || isPresentAt( player, _currentTick ) == false;
        }
        if ( bReady == false )
            return false;
        if ( pTickInput != nullptr )
        {
            outListInput = std::move( pTickInput->_listInput );
            _listTickInput.remove( _currentTick );
        }
        else
        {
            outListInput.assign( static_cast<size_t>( _playerCount ), vector<uint8>{} );
        }
        ++_currentTick;
        // 창 아래로 빠진 틱의 체크섬은 더 기다리지 않는다. 보고하지 않는 플레이어가 있어도 체크섬이 쌓이지 않게 하려는 것이다.
        // 틱은 하나씩 넘어가므로 빠지는 틱도 (지금 − kChecksumWindow − 1) 하나뿐이다. 그보다 앞의 틱은 이전 진행에서 이미 지웠다.
        if ( _currentTick > kChecksumWindow )
            _listTickChecksum.remove( _currentTick - kChecksumWindow - 1u );
        return true;
    }

    bool LockstepSession::evaluateChecksum( uint32 tick, const vector<int64>& listChecksum )
    {
        int64 expected = constant::invalid_index::kInt64;
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            if ( isPresentAt( player, tick ) == false )
                continue; // 이탈한 플레이어는 그 틱부터 다른 입력으로 진행했을 수 있으므로 비교하지 않는다
            const int64 value = listChecksum[static_cast<size_t>( player )];
            if ( value < 0 )
                return false;
            if ( expected < 0 )
                expected = value;
            if ( value != expected && _bDesynced == SW_FALSE )
            {
                _bDesynced  = SW_TRUE;
                _desyncTick = tick;
            }
        }
        return true;
    }

    void LockstepSession::storeChecksum( int32 player, uint32 tick, uint32 checksum )
    {
        const bool bInWindow       = tick + kChecksumWindow >= _currentTick && tick < _currentTick + kChecksumWindow;
        const bool bRejectChecksum = player < 0 || player >= _playerCount || _bDesynced == SW_TRUE || bInWindow == false;
        if ( bRejectChecksum )
            return;
        vector<int64>* pListChecksum = _listTickChecksum.find( tick );
        if ( pListChecksum == nullptr )
        {
            pListChecksum = &_listTickChecksum.claim( tick );
            pListChecksum->assign( static_cast<size_t>( _playerCount ), constant::invalid_index::kInt32 );
        }
        ( *pListChecksum )[static_cast<size_t>( player )] = static_cast<int64>( checksum );
        if ( evaluateChecksum( tick, *pListChecksum ) )
            _listTickChecksum.remove( tick );
    }

    void LockstepSession::reportChecksum( uint32 tick, uint32 checksum )
    {
        storeChecksum( _localPlayer, tick, checksum );
        LockstepChecksumBody body;
        body._matchID  = _matchID;
        body._player   = _localPlayer;
        body._tick     = tick;
        body._checksum = checksum;
        if ( _pHost != nullptr && _messageWriter.writeMessage<NetLockstepMessage::Table, NetLockstepChecksumMessage>( body ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::peers() );
    }

    void LockstepSession::applyLeave( int32 player, uint32 tick )
    {
        _listLeaveTick[static_cast<size_t>( player )] = tick;
        // 그 플레이어만 기다리던 체크섬은 이제 비교할 수 있다. 창 안을 틱 순서로 훑으며, 어긋난 첫 틱이 desync 틱이 된다.
        const uint32 windowFirst = _currentTick > kChecksumWindow ? _currentTick - kChecksumWindow : 0u;
        const uint32 windowEnd   = _currentTick + kChecksumWindow;
        for ( uint32 checkTick = MathUtil::max( tick, windowFirst ); checkTick < windowEnd; ++checkTick )
        {
            const vector<int64>* pListChecksum = _listTickChecksum.find( checkTick );
            if ( pListChecksum != nullptr && evaluateChecksum( checkTick, *pListChecksum ) )
                _listTickChecksum.remove( checkTick );
        }
    }

    void LockstepSession::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        const int32 player            = NetLockstepMessage::getConnectionPlayer( connectionID );
        const bool  bIgnoreDisconnect = _pHost == nullptr || _pHost->isServer() == false || player <= 0 || player >= _playerCount || hasLeft( player );
        if ( bIgnoreDisconnect )
            return;
        // 서버가 받은 마지막 입력의 다음 틱을 이탈 틱으로 한다. 그 이전의 입력은 이미 모두에게 신뢰 순서로 나갔고, 그 이후의 입력은 아무도 받지 못했다.
        const uint32 tick = MathUtil::max( _listNextInputTick[static_cast<size_t>( player )], _currentTick );
        applyLeave( player, tick );
        LockstepLeaveBody body;
        body._matchID = _matchID;
        body._player  = player;
        body._tick    = tick;
        if ( _messageWriter.writeMessage<NetLockstepMessage::Table, NetLockstepLeaveMessage>( body ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::all() );
    }

    NetHandleResult LockstepSession::receive( NetMessageKey<NetLockstepLeaveMessage>, const NetMessageContext& /*context*/, const LockstepLeaveBody& body )
    {
        const int32  player = body._player;
        const uint32 tick   = body._tick;
        // 이탈은 서버만 정한다.
        const bool bServer     = _pHost != nullptr && _pHost->isServer();
        const bool bApplyLeave = body._matchID == _matchID && bServer == false && 0 < player && player < _playerCount && hasLeft( player ) == false;
        if ( bApplyLeave )
            applyLeave( player, tick );
        return NetHandleResult::Handled;
    }

    NetHandleResult LockstepSession::receive( NetMessageKey<NetLockstepInputMessage>, const NetMessageContext& context, const LockstepInputBody& body )
    {
        const int32  player       = body._player;
        const uint32 tick         = body._tick;
        const bool   bServer      = _pHost != nullptr && _pHost->isServer();
        const bool   bWrongPlayer = NetLockstepMessage::isSpoofedPlayer( bServer, context._connectionID, player );
        if ( body._matchID != _matchID || bWrongPlayer )
            return NetHandleResult::Handled; // 지난 판의 늦은 입력이거나 남의 번호다
        if ( storeInput( player, tick, body._input ) == false || _pHost == nullptr )
            return NetHandleResult::Handled;
        // 그 플레이어의 첫 입력이다 — 이제 이 판을 열었다. 앞서 낸 입력은 그쪽이 씬을 읽는 동안(처리기 없음) · 지난 판일 때 버려졌으므로 다시 보낸다(겹친 것은 받는 쪽이 버린다).
        if ( tick == static_cast<uint32>( _inputDelay ) )
        {
            for ( int32 stored = 0; stored < _playerCount; ++stored )
            {
                const bool bOtherPlayerOnServer = bServer && stored != player;
                if ( stored == _localPlayer || bOtherPlayerOnServer )
                    resendInputs( stored, context._connectionID );
            }
        }
        (void)NetMessageRouter::relayToOtherPeers( *_pHost, context ); // 받아들인 입력만 전달한다. 버린 입력이 다른 클라이언트의 순서를 어지럽히지 않게 하려는 것이다
        return NetHandleResult::Handled;
    }

    NetHandleResult LockstepSession::receive( NetMessageKey<NetLockstepChecksumMessage>, const NetMessageContext& context, const LockstepChecksumBody& body )
    {
        const int32 player       = body._player;
        const bool  bServer      = _pHost != nullptr && _pHost->isServer();
        const bool  bWrongPlayer = NetLockstepMessage::isSpoofedPlayer( bServer, context._connectionID, player );
        if ( body._matchID != _matchID || bWrongPlayer )
            return NetHandleResult::Handled;
        storeChecksum( player, body._tick, body._checksum );
        if ( _pHost != nullptr )
            (void)NetMessageRouter::relayToOtherPeers( *_pHost, context );
        return NetHandleResult::Handled;
    }
} // namespace sw
