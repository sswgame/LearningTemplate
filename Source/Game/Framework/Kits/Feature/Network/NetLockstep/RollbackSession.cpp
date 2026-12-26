#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/RollbackSession.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/LockstepSession.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetSendBudget.h"

namespace sw
{
    RollbackSession::RollbackSession()
        : _listRecord{}
        , _listReceive{}
        , _listPeer{}
        , _listNewFrameScratch{}
        , _sendWindow{}
        , _settings{}
        , _pHost{ nullptr }
        , _pGame{ nullptr }
        , _playerCount{ 0 }
        , _localPlayer{ 0 }
        , _frame{ 0 }
        , _pendingRollbackFrame{ constant::invalid_index::kInt32 }
        , _rollbackCount{}
        , _stallCount{ 0 }
        , _messageWriter{}
        , _stateHashChannel{ *this }
        , _listHostState{}
        , _hostStateFrame{ constant::invalid_index::kInt32 }
        , _sentStateFrame{ 0 }
        , _correctionCount{}
        , _bStateTooLargeReported{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool RollbackSession::initialize( INetPeers* pHost, IRollbackGame* pGame, int32 playerCount, int32 localPlayer, const RollbackDesc& settings )
    {
        // 실패하면 시작하지 않은 세션으로 남긴다. 값을 범위 안으로 맞춰 돌지 않는다.
        // 설정 칸의 범위는 `RollbackDesc` 의 `PROPERTY( Min · Max )` 가 원본이다. 여기서는 칸 사이의 관계(내 번호 < 플레이어 수)만 따로 본다.
        _pGame                   = nullptr;
        const bool bPlayersValid = NetLockstepMessage::isValidPlayerSetup( playerCount, localPlayer );
        if ( pGame == nullptr || bPlayersValid == false )
        {
            SW_LOG_ERROR_ID( "Rollback.RefusedToStart", "RollbackSession: refused to start - game %#, players %#, local player %#", pGame != nullptr ? "set" : "missing", playerCount, localPlayer );
            return false;
        }
        if ( ConfigRangeUtil::validateRanges( settings, "RollbackSession" ) == false )
            return false;
        _pHost       = pHost;
        _pGame       = pGame;
        _playerCount = playerCount;
        _localPlayer = localPlayer;
        _settings    = settings;
        _listRecord.initialize( kHistorySize );
        _listReceive.assign( static_cast<size_t>( _playerCount ), NetInputReceiveBuffer{} );
        for ( NetInputReceiveBuffer& buffer : _listReceive )
        {
            buffer.initialize( kHistorySize, kInputFormat, NetInputWindowMode::Manual );
        }
        _sendWindow.initialize( kFrameWindow, kInputFormat );
        // 지연 프레임은 모두 중립 입력이다. 모두가 아는 값이므로 상대도 이미 확인한 것으로 둔다.
        PeerState peer;
        peer._ackedLocalFrame = _settings._inputDelay - 1;
        _listPeer.assign( static_cast<size_t>( _playerCount ), peer );
        _listNewFrameScratch.clear();
        _frame                = 0;
        _pendingRollbackFrame = constant::invalid_index::kInt32;
        _rollbackCount.reset();
        _correctionCount.reset();
        _stallCount = 0;
        _listHostState.clear();
        _hostStateFrame         = constant::invalid_index::kInt32;
        _sentStateFrame         = 0;
        _bStateTooLargeReported = SW_FALSE;
        moveReceiveWindows();
        const uint8 neutralInput = 0;
        for ( int32 frame = 0; frame < _settings._inputDelay; ++frame )
        {
            for ( int32 player = 0; player < _playerCount; ++player )
            {
                receiveInput( player, frame, neutralInput );
            }
            (void)_sendWindow.tryAppend( static_cast<uint32>( frame ), &neutralInput, 1 );
        }
        return true;
    }

    int32 RollbackSession::getConfirmedFrame() const
    {
        int32 confirmed = _frame;
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            confirmed = MathUtil::min( confirmed, getConfirmedInputFrame( player ) );
        }
        return confirmed;
    }

    bool RollbackSession::trySampleStateHash( uint64 /*hostTick*/, StateHashSample& outSample ) const
    {
        // 롤백의 같은 시각은 호스트 틱이 아니라 프레임 번호다
        const int32        frame   = getConfirmedFrame();
        const FrameRecord* pRecord = _pGame != nullptr && 0 <= frame && frame < _frame ? _listRecord.find( static_cast<uint32>( frame ) ) : nullptr;
        if ( pRecord == nullptr || pRecord->_listState.empty() )
            return false;
        Hasher builder;
        builder.add( pRecord->_listState.data(), pRecord->_listState.size() );
        outSample = StateHashSample{ static_cast<uint64>( frame ), builder.finish() };
        return true;
    }

    int32 RollbackSession::computeFrameLead() const
    {
        int32 lead = 0;
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            const PeerState& peer = _listPeer[static_cast<size_t>( player )];
            if ( player == _localPlayer || peer._reportedFrame < 0 )
                continue;
            // 두 이점에는 같은 망 지연이 들어 있다. 서로 빼면 지연은 사라지고 프레임 차이의 두 배가 남는다.
            lead = MathUtil::max( lead, ( peer._localAdvantage - peer._remoteAdvantage ) / 2 );
        }
        return lead;
    }

    void RollbackSession::receiveInput( int32 player, int32 frame, uint8 input )
    {
        const bool bInvalidInputFrame = player < 0 || player >= _playerCount || frame < 0;
        if ( bInvalidInputFrame )
            return;
        // 창 [지금 − 창, 지금 + 창) 밖의 입력과 이미 있는 입력(다시 보낸 것)은 버퍼가 버린다.
        if ( _listReceive[static_cast<size_t>( player )].store( static_cast<uint32>( frame ), &input, 1 ) )
            markMisprediction( player, frame, input );
    }

    void RollbackSession::markMisprediction( int32 player, int32 frame, uint8 input )
    {
        // 이미 예측으로 진행한 프레임인데 입력이 다르면 되감아야 한다.
        if ( frame >= _frame )
            return;
        const FrameRecord* pRecord       = _listRecord.find( static_cast<uint32>( frame ) );
        const bool         bMispredicted = pRecord != nullptr && pRecord->_listInput.size() == static_cast<size_t>( _playerCount ) &&
                                           pRecord->_listInput[static_cast<size_t>( player )] != input;
        if ( bMispredicted )
            _pendingRollbackFrame = _pendingRollbackFrame < 0 ? frame : MathUtil::min( _pendingRollbackFrame, frame );
    }

    void RollbackSession::moveReceiveWindows()
    {
        // 링 버퍼(128슬롯)를 두 반쪽으로 쓴다. 창 안의 프레임끼리는 슬롯을 덮어쓰지 않고, 예측과 되감기가 읽는 지난 64프레임도 남는다.
        const uint32 first = static_cast<uint32>( MathUtil::max( 0, _frame - kFrameWindow ) );
        const uint32 end   = static_cast<uint32>( _frame + kFrameWindow );
        for ( NetInputReceiveBuffer& buffer : _listReceive )
        {
            buffer.setWindow( first, end );
        }
    }

    int32 RollbackSession::getConfirmedInputFrame( int32 player ) const
    {
        return static_cast<int32>( _listReceive[static_cast<size_t>( player )].getFirstMissingTick() ) - 1;
    }

    uint8 RollbackSession::predictInput( int32 player, int32 frame ) const
    {
        // 그 프레임의 입력이 있으면 그것을 쓴다. 없으면 가장 최근에 받은 입력을 쓰며, 같은 버튼을 계속 누르고 있다고 본다.
        const uint32         lowestFrame = static_cast<uint32>( MathUtil::max( 0, frame - kFrameWindow ) );
        const NetInputEntry* pEntry      = _listReceive[static_cast<size_t>( player )].findLatestAtOrBefore( static_cast<uint32>( frame ), lowestFrame );
        return pEntry != nullptr ? pEntry->_bytes[0] : static_cast<uint8>( 0 );
    }

    void RollbackSession::rollbackTo( int32 frame )
    {
        const FrameRecord* pStart = _listRecord.find( static_cast<uint32>( frame ) );
        if ( pStart == nullptr )
            return; // 기록 밖이라 고칠 수 없다. 최대 예측 안에서는 생기지 않는다
        _pGame->loadState( pStart->_listState );
        _rollbackCount.add();
        for ( int32 replay = frame; replay < _frame; ++replay )
        {
            FrameRecord& record = _listRecord.claim( static_cast<uint32>( replay ) );
            if ( replay != frame )
                _pGame->saveState( record._listState );
            record._listInput.resize( static_cast<size_t>( _playerCount ) );
            for ( int32 player = 0; player < _playerCount; ++player )
            {
                record._listInput[static_cast<size_t>( player )] = predictInput( player, replay );
            }
            _pGame->advanceFrame( record._listInput, true );
        }
    }

    bool RollbackSession::corruptConfirmedFrame( uint8 inputMask )
    {
        if ( _pGame != nullptr && _pendingRollbackFrame >= 0 )
        {
            // 확정됐지만 아직 되감지 않은 프레임이 있다 — 먼저 고쳐야 갈라놓은 상태를 그 되감기가 지우지 않는다.
            rollbackTo( _pendingRollbackFrame );
            _pendingRollbackFrame = constant::invalid_index::kInt32;
        }
        // 갈라놓을 상태는 그다음 프레임의 시작 상태다 — 그 기록이 있어야(지금 프레임보다 앞) 견줄 수 있다.
        const int32 frame = MathUtil::min( getConfirmedFrame(), _frame - 2 );
        if ( _pGame == nullptr || frame < 0 )
            return false;
        const FrameRecord* pRecord = _listRecord.find( static_cast<uint32>( frame ) );
        const FrameRecord* pNext   = _listRecord.find( static_cast<uint32>( frame + 1 ) );
        if ( pRecord == nullptr || pNext == nullptr )
            return false;
        vector<uint8> listInput = pRecord->_listInput;
        listInput[static_cast<size_t>( _localPlayer )] ^= inputMask;
        vector<uint8> listState;
        _pGame->loadState( pRecord->_listState );
        _pGame->advanceFrame( listInput, true );
        _pGame->saveState( listState );
        const bool bDiverged = listState != pNext->_listState;
        if ( bDiverged )
            _listRecord.claim( static_cast<uint32>( frame + 1 ) )._listState = std::move( listState );
        rollbackTo( frame + 1 );
        return bDiverged;
    }

    void RollbackSession::sendLocalInputs()
    {
        if ( _pHost == nullptr )
            return;
        // 모두가 확인한 다음 프레임부터 싣는다. 상대가 아직 못 받은 입력은 확인이 올라갈 때까지 메시지마다 다시 싣는다(`NetInputSendWindow`).
        int32 acked = getConfirmedInputFrame( _localPlayer );
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            if ( player != _localPlayer )
                acked = MathUtil::min( acked, _listPeer[static_cast<size_t>( player )]._ackedLocalFrame );
        }
        _sendWindow.acknowledge( static_cast<uint32>( acked + 1 ) );
        BitWriter& writer = _messageWriter.beginMessage<NetLockstepMessage::Table, NetLockstepMessage::RollbackInput>();
        writer.writeVarUint( _settings._matchID );
        writer.writeVarUint( static_cast<uint64>( _localPlayer ) );
        writer.writeVarUint( static_cast<uint64>( _frame ) );
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            writer.writeVarUint( _listReceive[static_cast<size_t>( player )].getFirstMissingTick() );
            writer.writeVarInt( _listPeer[static_cast<size_t>( player )]._localAdvantage );
        }
        // 확인되지 않은 내 입력은 (예측 + 지연) × 2 + 1 프레임을 넘지 않는다(static_assert). 그래서 예산(1024 B)에 닿지 않는다.
        NetSendBudget budget( NetConnection::kMaxSingleMessageSize );
        budget.reserveBits( writer.getBitCount() );
        (void)_sendWindow.write( writer, budget ); // 실은 수는 쓰지 않는다. 예산이 넘치지 않기 때문이다(위 주석)
        (void)_messageWriter.send( *_pHost, NetSendTarget::peers() );
    }

    void RollbackSession::sendHostState()
    {
        // 프레임 시작 전 상태는 그 앞의 입력에만 달린다 - 확인된 것 중 기록이 있는 가장 새 프레임을 보낸다.
        const int32 frame = MathUtil::min( getConfirmedFrame(), _frame - 1 );
        if ( _pHost == nullptr || frame < _sentStateFrame + kStateInterval )
            return;
        const FrameRecord* pRecord  = _listRecord.find( static_cast<uint32>( frame ) );
        const bool         bNoState = pRecord == nullptr || pRecord->_listState.empty();
        if ( bNoState )
            return;
        if ( pRecord->_listState.size() > kMaxStateBytes )
        {
            // 넘는 상태는 한 메시지에 실리지 않아 보내지 않는다. 알리지 않으면 호스트 정정이 꺼진 줄 모른 채 어긋난 판이 이어진다(판마다 한 번).
            if ( _bStateTooLargeReported == SW_TRUE )
                return;
            _bStateTooLargeReported = SW_TRUE;
            SW_LOG_ERROR_ID( "Rollback.StateTooLargeToCorrect", "RollbackSession: 프레임 상태가 %# 바이트라 상한 %# 바이트를 넘습니다 - 호스트의 확정 상태를 보내지 않아 어긋난 클라이언트가 고쳐지지 않습니다",
                             pRecord->_listState.size(), kMaxStateBytes );
            return;
        }
        BitWriter& writer = _messageWriter.beginMessage<NetLockstepMessage::Table, NetLockstepMessage::RollbackState>();
        writer.writeVarUint( _settings._matchID );
        writer.writeVarUint( static_cast<uint64>( frame ) );
        writer.writeVarUint( pRecord->_listState.size() );
        writer.writeBytes( pRecord->_listState.data(), static_cast<int32>( pRecord->_listState.size() ) );
        (void)_messageWriter.send( *_pHost, NetSendTarget::peers() );
        _sentStateFrame = frame;
    }

    void RollbackSession::applyHostState()
    {
        // 그 프레임을 지났고 입력이 모두 확인된 뒤에 견준다. 예측 중인 상태는 다른 것이 정상이다.
        const bool bAhead = _hostStateFrame >= _frame || _hostStateFrame > getConfirmedFrame();
        if ( _hostStateFrame < 0 || bAhead )
            return;
        const FrameRecord* pRecord = _listRecord.find( static_cast<uint32>( _hostStateFrame ) );
        if ( pRecord != nullptr && pRecord->_listState != _listHostState )
        {
            SW_LOG_WARNING_ID( "Rollback.StateCorrected", "RollbackSession: the state of frame %# differs from the host - taking the host's state", _hostStateFrame );
            _listRecord.claim( static_cast<uint32>( _hostStateFrame ) )._listState = _listHostState;
            _correctionCount.add();
            rollbackTo( _hostStateFrame );
        }
        _hostStateFrame = constant::invalid_index::kInt32;
    }

    NetHandleResult RollbackSession::receive( NetLockstepMessage::RollbackState, const NetMessageContext& /*context*/, BitReader& body )
    {
        const uint32 matchID = body.readVarUint<uint32>();
        const int32  frame   = body.readVarUint<int32>();
        const uint32 size    = body.readVarUint<uint32>();
        const bool   bSize   = 0 < size && size <= kMaxStateBytes;
        const bool   bHeader = body.hasFailed() == false && frame >= 0;
        if ( bHeader == false || bSize == false )
            return NetHandleResult::Malformed;
        vector<uint8> listState( size );
        if ( body.readBytes( listState.data(), static_cast<int32>( size ) ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        // 서버가 정본이라 서버는 받지 않는다. 지난 판의 늦은 메시지는 버린다.
        const bool bClient = _pHost != nullptr && _pHost->isServer() == false;
        if ( bClient && matchID == _settings._matchID )
        {
            _hostStateFrame = frame;
            _listHostState  = std::move( listState );
        }
        return NetHandleResult::Handled;
    }

    bool RollbackSession::advanceFrame( uint8 localInput )
    {
        if ( _pGame == nullptr )
            return false;
        receiveInput( _localPlayer, _frame + _settings._inputDelay, localInput );
        (void)_sendWindow.tryAppend( static_cast<uint32>( _frame + _settings._inputDelay ), &localInput, 1 ); // 멈춘 프레임에 다시 내면 처음 값이 남는다
        sendLocalInputs();
        if ( _pendingRollbackFrame >= 0 )
        {
            rollbackTo( _pendingRollbackFrame );
            _pendingRollbackFrame = constant::invalid_index::kInt32;
        }
        if ( _pHost != nullptr && _pHost->isServer() )
            sendHostState();
        else
            applyHostState();
        // 너무 앞서면 기다린다. 예측이 길수록 되감기가 길어지고 화면이 튀기 때문이다.
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            if ( _frame - getConfirmedInputFrame( player ) > _settings._maxPrediction )
            {
                ++_stallCount;
                return false;
            }
        }
        if ( _settings._maxFrameAdvantage > 0 && computeFrameLead() > _settings._maxFrameAdvantage )
            return false;
        FrameRecord& record = _listRecord.claim( static_cast<uint32>( _frame ) );
        _pGame->saveState( record._listState );
        record._listInput.resize( static_cast<size_t>( _playerCount ) );
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            record._listInput[static_cast<size_t>( player )] = predictInput( player, _frame );
        }
        _pGame->advanceFrame( record._listInput, false );
        ++_frame;
        moveReceiveWindows();
        return true;
    }

    void RollbackSession::onWorldOpened( uint32 generation )
    {
        // 한 프레임이라도 냈으면 판이 이미 돈다 - 번호를 바꾸면 상대와 갈라지므로 바꾸지 않는다.
        const bool bChangeMatch = _pGame != nullptr && _settings._bMatchFollowsWorld && generation != _settings._matchID && _frame == 0;
        if ( bChangeMatch )
            _settings._matchID = generation;
    }

    NetHandleResult RollbackSession::receive( NetLockstepMessage::RollbackInput, const NetMessageContext& context, BitReader& body )
    {
        const uint32 matchID     = body.readVarUint<uint32>();
        const int32  player      = body.readVarUint<int32>();
        const int32  remoteFrame = body.readVarUint<int32>();
        if ( body.hasFailed() )
            return NetHandleResult::Malformed;
        if ( matchID != _settings._matchID )
            return NetHandleResult::Handled; // 지난 판의 늦은 메시지다 — 프레임 창 밖이라고 상대를 끊지 않는다
        const bool bIgnoreInput = player < 0 || player >= _playerCount || player == _localPlayer;
        if ( bIgnoreInput )
            return NetHandleResult::Handled; // 시작 전이거나 다른 판의 메시지이다
        const bool bServer = _pHost != nullptr && _pHost->isServer();
        if ( NetLockstepMessage::isSpoofedPlayer( bServer, context._connectionID, player ) )
            return NetHandleResult::Handled;
        int32 ackedLocalFrame = constant::invalid_index::kInt32;
        int32 advantage       = 0;
        for ( int32 index = 0; index < _playerCount; ++index )
        {
            const int32 acked         = body.readVarUint<int32>() - 1;
            const int32 peerAdvantage = body.readVarInt<int32>();
            if ( index == _localPlayer )
            {
                ackedLocalFrame = acked;
                advantage       = peerAdvantage;
            }
        }
        // 상대가 보낸 정수는 프레임 창 안이어야 한다 — 그대로 빼고 나누면 int32 가 넘치고(UB) 다른 참가자를 한없이 기다리게 할 수 있다(감사 N-15, GGPO 는 창 안으로 자른다)
        const bool bOutsideFrameWindow = remoteFrame > _frame + kFrameWindow || advantage < -kFrameWindow || advantage > kFrameWindow;
        if ( bOutsideFrameWindow )
            return NetHandleResult::Malformed;
        // 입력 묶음이 손상됐으면 하나도 넣지 않는다. 창 밖이거나 이미 받은 프레임은 버퍼가 버린다.
        NetInputReceiveBuffer& buffer = _listReceive[static_cast<size_t>( player )];
        if ( body.hasFailed() || buffer.read( body, &_listNewFrameScratch ) == false )
            return NetHandleResult::Malformed; // 번들은 메시지 끝이다 — 잘림 · 남는 바이트면 하나도 넣지 않는다
        PeerState& peer = _listPeer[static_cast<size_t>( player )];
        // 확인은 늘어나기만 한다. 비신뢰 채널이라 늦게 도착한 오래된 메시지가 있을 수 있다. 내가 아직 만들지 않은 프레임은 확인할 수 없다.
        peer._ackedLocalFrame = MathUtil::max( peer._ackedLocalFrame, MathUtil::min( ackedLocalFrame, getConfirmedInputFrame( _localPlayer ) ) );
        if ( remoteFrame >= peer._reportedFrame )
        {
            peer._reportedFrame   = remoteFrame;
            peer._localAdvantage  = _frame - remoteFrame;
            peer._remoteAdvantage = advantage;
        }
        for ( const uint32 newFrame : _listNewFrameScratch )
        {
            markMisprediction( player, static_cast<int32>( newFrame ), buffer.find( newFrame )->_bytes[0] );
        }
        if ( _pHost != nullptr )
            (void)NetMessageRouter::relayToOtherPeers( *_pHost, context );
        return NetHandleResult::Handled;
    }
} // namespace sw
