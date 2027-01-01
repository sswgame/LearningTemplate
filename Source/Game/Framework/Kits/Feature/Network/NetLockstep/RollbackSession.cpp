#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/RollbackSession.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/LockstepSession.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    RollbackSession::RollbackSession()
        : _listRecord{}
        , _listReceive{}
        , _listPeer{}
        , _sendWindow{}
        , _settings{}
        , _bStateTooLargeReported{ SW_FALSE }
        , _reserved{ 0 }
        , _pHost{ nullptr }
        , _pGame{ nullptr }
        , _playerCount{ 0 }
        , _localPlayer{ 0 }
        , _frame{ 0 }
        , _pendingRollbackFrame{ constant::InvalidIndex::kInt32 }
        , _stallCount{ 0 }
        , _messageWriter{}
        , _stateHashChannel{ *this }
        , _listHostState{}
        , _listHostBaseline{}
        , _hostStateBytes{ 0 }
        , _movingStateFrame{ constant::InvalidIndex::kInt32 }
        , _hostStateFrame{ constant::InvalidIndex::kInt32 }
        , _sentStateFrame{ 0 }
    {
    }

    bool RollbackSession::initialize( INetPeers* pHost, IRollbackGame* pGame, int32 playerCount, int32 localPlayer, const RollbackDesc& settings )
    {
        // 실패하면 시작하지 않은 세션으로 남긴다. 값을 범위 안으로 맞춰 돌지 않는다.
        // 설정 칸의 범위는 `RollbackDesc` 의 `PROPERTY( Min · Max )` 가 원본이다. 여기서는 칸 사이의 관계(내 번호 < 플레이어 수)만 따로 본다.
        _pGame                   = nullptr;
        const bool bPlayersValid = NetLockstepMessage::isValidPlayerSetup( playerCount, localPlayer ) && playerCount <= RollbackInputBody::kMaxPlayers;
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
        _frame                = 0;
        _pendingRollbackFrame = constant::InvalidIndex::kInt32;
        _rollbackCount.reset();
        _correctionCount.reset();
        _stallCount = 0;
        _listHostState.clear();
        _listHostBaseline.clear();
        _hostStateBytes         = 0;
        _movingStateFrame       = constant::InvalidIndex::kInt32;
        _hostStateFrame         = constant::InvalidIndex::kInt32;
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
            _pendingRollbackFrame = constant::InvalidIndex::kInt32;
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
        RollbackInputBody body;
        body._matchID = _settings._matchID;
        body._player  = _localPlayer;
        body._frame   = _frame;
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            body._listPeer.push_back( RollbackPeerBody{ _listReceive[static_cast<size_t>( player )].getFirstMissingTick(), _listPeer[static_cast<size_t>( player )]._localAdvantage } );
        }
        // 확인되지 않은 내 입력은 (예측 + 지연) × 2 + 1 프레임을 넘지 않는다(static_assert). 프레임마다 1 바이트라 메시지 상한(1024 B)에 닿지 않는다.
        body._firstInputFrame    = _sendWindow.getFirstPendingTick();
        const int32 pendingCount = MathUtil::min( _sendWindow.getPendingCount(), kFrameWindow );
        for ( int32 index = 0; index < pendingCount; ++index )
        {
            body._listInput.push_back( _sendWindow.getEntry( body._firstInputFrame + static_cast<uint32>( index ) )._bytes[0] );
        }
        if ( _messageWriter.writeMessage<NetLockstepMessage::Table, NetLockstepRollbackInputMessage>( body ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::peers() );
    }

    size_t RollbackSession::computePieceBytes( size_t stateBytes, size_t offset )
    {
        return MathUtil::min( static_cast<size_t>( NetStateDelta::getMaxStateBytes() ), stateBytes - offset );
    }

    void RollbackSession::sendHostState()
    {
        if ( _pHost == nullptr )
            return;
        if ( _movingStateFrame < 0 && beginHostState() == false )
            return;
        bool bAllSent = true;
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            if ( player == _localPlayer )
                continue;
            sendHostStatePiece( player );
            bAllSent = bAllSent && _listPeer[static_cast<size_t>( player )]._sentStateBytes == _listHostState.size();
        }
        if ( bAllSent == false )
            return;
        std::swap( _listHostBaseline, _listHostState );
        _movingStateFrame = constant::InvalidIndex::kInt32;
    }

    bool RollbackSession::beginHostState()
    {
        // 프레임 시작 전 상태는 그 앞의 입력에만 달린다 - 확인된 것 중 기록이 있는 가장 새 프레임을 보낸다.
        const int32 frame = MathUtil::min( getConfirmedFrame(), _frame - 1 );
        if ( frame < _sentStateFrame + kStateInterval )
            return false;
        const FrameRecord* pRecord  = _listRecord.find( static_cast<uint32>( frame ) );
        const bool         bNoState = pRecord == nullptr || pRecord->_listState.empty();
        if ( bNoState )
            return false;
        const int32 maxStateBytes = NetStateDelta::getMaxSplitStateBytes();
        if ( pRecord->_listState.size() > static_cast<size_t>( maxStateBytes ) )
        {
            // 알리지 않으면 호스트 정정이 꺼진 줄 모른 채 어긋난 판이 이어진다(판마다 한 번).
            if ( _bStateTooLargeReported == SW_TRUE )
                return false;
            _bStateTooLargeReported = SW_TRUE;
            SW_LOG_ERROR_ID( "Rollback.StateTooLargeToCorrect", "RollbackSession: 프레임 상태가 %# 바이트라 상한 %# 바이트를 넘습니다 - 호스트의 확정 상태를 보내지 않아 어긋난 클라이언트가 고쳐지지 않습니다",
                             pRecord->_listState.size(), maxStateBytes );
            return false;
        }
        _listHostState    = pRecord->_listState; // 다 보내는 동안 기록이 덮여도 그대로다
        _movingStateFrame = frame;
        _sentStateFrame   = frame;
        for ( PeerState& peer : _listPeer )
        {
            peer._sentStateBytes = 0;
        }
        return true;
    }

    void RollbackSession::sendHostStatePiece( int32 player )
    {
        size_t&      offset     = _listPeer[static_cast<size_t>( player )]._sentStateBytes;
        const size_t stateBytes = _listHostState.size();
        if ( offset == stateBytes )
            return;
        const size_t        pieceBytes = computePieceBytes( stateBytes, offset );
        const uint8* const  pPiece     = _listHostState.data() + offset;
        const vector<uint8> piece( pPiece, pPiece + pieceBytes );
        RollbackStateBody   body;
        body._matchID    = _settings._matchID;
        body._frame      = _movingStateFrame;
        body._stateBytes = static_cast<uint32>( stateBytes );
        body._offset     = static_cast<uint32>( offset );
        bool bDelta      = _listHostBaseline.size() == stateBytes;
        if ( bDelta )
        {
            const uint8* const pBaseline = _listHostBaseline.data() + offset;
            bDelta                       = NetStateDelta::tryCompareChunks( vector<uint8>( pBaseline, pBaseline + pieceBytes ), piece, body._changedGroup, body._state );
        }
        if ( bDelta == false )
        {
            body._changedGroup = DynamicBitset{};
            body._state        = piece;
        }
        const bool bSent = _messageWriter.writeMessage<NetLockstepMessage::Table, NetLockstepRollbackStateMessage>( body ) &&
                           _messageWriter.send( *_pHost, NetSendTarget::connection( NetLockstepMessage::getPlayerConnection( player ) ), NetSendMode::failOnFull() ) != 0;
        if ( bSent )
            offset += pieceBytes;
    }

    void RollbackSession::applyHostState()
    {
        // 그 프레임을 지났고 입력이 모두 확인된 뒤에 견준다. 예측 중인 상태는 다른 것이 정상이다.
        const bool bAhead = _hostStateFrame >= _frame || _hostStateFrame > getConfirmedFrame();
        if ( _hostStateFrame < 0 || bAhead )
            return;
        const FrameRecord* pRecord = _listRecord.find( static_cast<uint32>( _hostStateFrame ) );
        if ( pRecord == nullptr )
        {
            SW_LOG_WARNING_ID( "Rollback.StateArrivedTooLate", "RollbackSession: 호스트의 프레임 %# 상태(%# 바이트)가 기록 %# 프레임보다 늦게 닿아 견주지 못했습니다 - 상태를 줄이거나 송신 상한을 올립니다",
                               _hostStateFrame, _listHostBaseline.size(), kHistorySize );
        }
        else if ( pRecord->_listState != _listHostBaseline )
        {
            SW_LOG_WARNING_ID( "Rollback.StateCorrected", "RollbackSession: the state of frame %# differs from the host - taking the host's state", _hostStateFrame );
            _listRecord.claim( static_cast<uint32>( _hostStateFrame ) )._listState = _listHostBaseline;
            _correctionCount.add();
            rollbackTo( _hostStateFrame );
        }
        _hostStateFrame = constant::InvalidIndex::kInt32;
    }

    NetHandleResult RollbackSession::receive( NetMessageKey<NetLockstepRollbackStateMessage>, const NetMessageContext& /*context*/, const RollbackStateBody& body )
    {
        // 서버가 정본이라 서버는 받지 않는다. 지난 판의 늦은 메시지는 버린다.
        const bool bClient = _pHost != nullptr && _pHost->isServer() == false;
        if ( bClient == false || body._matchID != _settings._matchID )
            return NetHandleResult::Handled;
        // 전체 크기 · 자리는 상대가 적은 수다. 상한 안인지 먼저 보고, 조각은 모은 만큼 바로 뒤에서 이어져야 한다(신뢰 순서 채널이라 서버는 건너뛰지 않는다).
        const bool bInRange = body._offset < body._stateBytes && body._stateBytes <= static_cast<uint32>( NetStateDelta::getMaxSplitStateBytes() );
        if ( bInRange == false )
            return NetHandleResult::Malformed;
        if ( body._offset == 0 )
        {
            _listHostState.clear();
            _hostStateBytes   = body._stateBytes;
            _movingStateFrame = body._frame;
        }
        const bool bSameState = body._frame == _movingStateFrame && body._stateBytes == _hostStateBytes;
        if ( bSameState == false || body._offset != _listHostState.size() )
            return NetHandleResult::Malformed;
        const size_t  pieceBytes = computePieceBytes( body._stateBytes, body._offset );
        vector<uint8> piece;
        if ( body._changedGroup.empty() )
        {
            piece = body._state;
        }
        else
        {
            if ( _listHostBaseline.size() != body._stateBytes )
                return NetHandleResult::Malformed; // 바뀐 것만 온 조각인데 이을 지난 상태가 없다
            const uint8* const pBaseline = _listHostBaseline.data() + body._offset;
            piece.assign( pBaseline, pBaseline + pieceBytes );
            if ( NetStateDelta::tryApplyChunks( body._changedGroup, body._state, piece ) == false )
                return NetHandleResult::Malformed;
        }
        if ( piece.size() != pieceBytes )
            return NetHandleResult::Malformed;
        _listHostState.insert( _listHostState.end(), piece.begin(), piece.end() );
        if ( _listHostState.size() == body._stateBytes )
        {
            std::swap( _listHostBaseline, _listHostState );
            _listHostState.clear();
            _hostStateFrame   = body._frame;
            _movingStateFrame = constant::InvalidIndex::kInt32;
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
            _pendingRollbackFrame = constant::InvalidIndex::kInt32;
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

    NetHandleResult RollbackSession::receive( NetMessageKey<NetLockstepRollbackInputMessage>, const NetMessageContext& context, const RollbackInputBody& body )
    {
        const int32 player      = body._player;
        const int32 remoteFrame = body._frame;
        if ( body._matchID != _settings._matchID )
            return NetHandleResult::Handled; // 지난 판의 늦은 메시지다 — 프레임 창 밖이라고 상대를 끊지 않는다
        if ( player >= _playerCount || player == _localPlayer )
            return NetHandleResult::Handled; // 시작 전이거나 다른 판의 메시지이다
        const bool bServer = _pHost != nullptr && _pHost->isServer();
        if ( NetLockstepMessage::isSpoofedPlayer( bServer, context._connectionID, player ) )
            return NetHandleResult::Handled;
        if ( body._listPeer.size() != static_cast<size_t>( _playerCount ) )
            return NetHandleResult::Malformed; // 같은 판인데 플레이어 수가 다르다
        const RollbackPeerBody& localPlayer = body._listPeer[static_cast<size_t>( _localPlayer )];
        const int32             advantage   = localPlayer._localAdvantage;
        // 상대가 보낸 정수는 프레임 창 안이어야 한다 — 그대로 빼고 나누면 int32 가 넘치고(UB) 다른 참가자를 한없이 기다리게 할 수 있다(감사 N-15, GGPO 는 창 안으로 자른다)
        const bool bOutsideFrameWindow = remoteFrame > _frame + kFrameWindow || advantage < -kFrameWindow || advantage > kFrameWindow;
        if ( bOutsideFrameWindow )
            return NetHandleResult::Malformed;
        PeerState& peer = _listPeer[static_cast<size_t>( player )];
        // 확인은 늘어나기만 한다. 비신뢰 채널이라 늦게 도착한 오래된 메시지가 있을 수 있다. 내가 아직 만들지 않은 프레임은 확인할 수 없다.
        const uint32 madeFrameEnd = static_cast<uint32>( getConfirmedInputFrame( _localPlayer ) + 1 );
        peer._ackedLocalFrame     = MathUtil::max( peer._ackedLocalFrame, static_cast<int32>( MathUtil::min( localPlayer._firstMissingFrame, madeFrameEnd ) ) - 1 );
        if ( remoteFrame >= peer._reportedFrame )
        {
            peer._reportedFrame   = remoteFrame;
            peer._localAdvantage  = _frame - remoteFrame;
            peer._remoteAdvantage = advantage;
        }
        uint32 inputFrame = body._firstInputFrame;
        for ( const uint8 input : body._listInput )
        {
            receiveInput( player, static_cast<int32>( inputFrame++ ), input ); // 창 밖이거나 이미 받은 프레임은 버퍼가 버린다
        }
        if ( _pHost != nullptr )
            (void)NetMessageRouter::relayToOtherPeers( *_pHost, context );
        return NetHandleResult::Handled;
    }
} // namespace sw
