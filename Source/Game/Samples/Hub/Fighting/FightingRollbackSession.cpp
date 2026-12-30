#include "pch.h"

#include "Game/Samples/Hub/Fighting/FightingRollbackSession.h"

#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    FightingRollbackSession::FightingRollbackSession()
        : _session{}
        , _link{}
        , _listHeldEvent{}
        , _listPolled{}
        , _listStateScratch{}
        , _listInputScratch{}
        , _listSetupSnapshot{}
        , _pMatch{ nullptr }
        , _pSetup{ nullptr }
        , _stepSeconds{ 0.0f }
        , _nextFrame{ 0 }
        , _bFault{ SW_FALSE }
        , _bCorruptRequested{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    FightingRollbackSession::~FightingRollbackSession()
    {
        close();
    }

    bool FightingRollbackSession::open()
    {
        close();
        if ( _link.attach( _session ) == false )
            return false;
        if ( _link.isAttached() == false )
            return true; // 혼자 하는 판이다
        RollbackDesc config;
        // 클라이언트는 서버의 세대를 받기 전에 열릴 수 있다 - 세션이 `onWorldOpened` 로 새 세대를 따라간다.
        config._matchID            = _link.getWorldGeneration();
        config._bMatchFollowsWorld = true;
        const int32 localPlayer    = _link.getLocalPlayer();
        if ( _session.initialize( &_link.getPeers(), this, kPlayerCount, localPlayer, config ) == false )
        {
            _link.close();
            return false; // 까닭은 세션이 남겼다
        }
        // 해시 이력(`-gv_stateHashHistory`)이 켜져 있으면 확인된 프레임의 해시를 `rollback` 줄로 남긴다 — 두 쪽 이력을 프레임 번호로 견주면 처음 갈린 프레임이 나온다.
        StateHashHistorySubsystem* const pHistory = GameInstanceSubsystem::findSubsystem<StateHashHistorySubsystem>();
        if ( pHistory != nullptr && pHistory->isRecording() )
            _hashSubscription = pHistory->registerChannel( "rollback", &_session.getStateHashProvider() );
        SW_LOG_INFO_ID( "FightingRollback.Opened", "[Fighting] rollback match - you are player %# (%#)", localPlayer, localPlayer == 0 ? "host, left" : "client, right" );
        return true;
    }

    void FightingRollbackSession::close()
    {
        _link.close();
        _hashSubscription.reset();
        _listSetupSnapshot.clear();
        _pMatch            = nullptr;
        _pSetup            = nullptr;
        _nextFrame         = 0;
        _bFault            = SW_FALSE;
        _bCorruptRequested = SW_FALSE;
        _listHeldEvent.clear();
    }

    bool FightingRollbackSession::releaseLostSession()
    {
        return _link.closeIfPeerLost( _session.getMatchID(), _bFault != SW_FALSE, [this]()
        { close(); } );
    }

    bool FightingRollbackSession::advance( FightingMatch& match, FightingMatchSetup& setup, float32 stepSeconds, uint8 localByte )
    {
        if ( isActive() == false || _link.isPeerInWorld( _session.getMatchID() ) == false )
            return false;
        _listSetupSnapshot.resize( RollbackSession::kHistorySize );
        _pMatch      = &match;
        _pSetup      = &setup;
        _stepSeconds = stepSeconds;
        // 준비(밴픽)는 판 바이트로 고칠 수 없어 대전 중에만 갈라놓는다.
        const bool bCorrupt = _bCorruptRequested == SW_TRUE && setup.isActive() == false;
        if ( bCorrupt && _session.corruptConfirmedFrame( kCorruptButtonMask ) )
            _bCorruptRequested = SW_FALSE;
        const bool bAdvanced = _session.advanceFrame( localByte );
        _pMatch              = nullptr;
        _pSetup              = nullptr;
        return bAdvanced;
    }

    void FightingRollbackSession::collectConfirmedEvents( vector<FightingEvent>& outListEvent )
    {
        if ( isActive() == false )
            return;
        // 확인된 프레임은 입력이 모두 정해져 다시 바뀌지 않는다. 알림이 난 프레임이 그 안이면 내보낸다(번호순으로 쌓였다).
        const int32 confirmedFrame = _session.getConfirmedFrame();
        size_t      keptCount      = 0;
        for ( size_t index = 0; index < _listHeldEvent.size(); ++index )
        {
            if ( _listHeldEvent[index]._frame <= confirmedFrame )
            {
                outListEvent.push_back( _listHeldEvent[index]._event );
                continue;
            }
            if ( keptCount != index )
                _listHeldEvent[keptCount] = _listHeldEvent[index];
            ++keptCount;
        }
        _listHeldEvent.resize( keptCount );
    }

    void FightingRollbackSession::saveState( vector<uint8>& outStateBuffer )
    {
        SetupSnapshot& snapshot = _listSetupSnapshot[static_cast<size_t>( _nextFrame % RollbackSession::kHistorySize )];
        snapshot._frame         = _nextFrame;
        snapshot._setup.reset();
        // 준비 상태도 해시가 견주도록 바이트에 넣는다 — 갈라지면 `rollback` 해시 줄에서 보인다.
        uint64 arrSetup[kSetupDigestCount] = {};
        computeSetupDigest( arrSetup );
        if ( _pSetup->isActive() )
            snapshot._setup = *_pSetup;
        _pMatch->saveState( _listStateScratch ); // 저장하지 못하면 빈 바이트다(`loadState` 가 거절한다)
        constexpr size_t kHeader = sizeof( int32 ) + sizeof( arrSetup );
        outStateBuffer.resize( kHeader + _listStateScratch.size() );
        Memory::copy( outStateBuffer.data(), &_nextFrame, sizeof( int32 ) );
        Memory::copy( outStateBuffer.data() + sizeof( int32 ), arrSetup, sizeof( arrSetup ) );
        if ( _listStateScratch.empty() == false )
            Memory::copy( outStateBuffer.data() + kHeader, _listStateScratch.data(), _listStateScratch.size() );
    }

    void FightingRollbackSession::loadState( const vector<uint8>& stateBuffer )
    {
        int32            frame   = 0;
        constexpr size_t kHeader = sizeof( frame ) + kSetupDigestCount * sizeof( uint64 );
        if ( stateBuffer.size() <= kHeader )
        {
            _bFault = SW_TRUE; // 저장 때 판 바이트를 쓰지 못했다 - 이 판은 되감을 수 없다
            return;
        }
        Memory::copy( &frame, stateBuffer.data(), sizeof( frame ) );
        _listStateScratch.resize( stateBuffer.size() - kHeader );
        Memory::copy( _listStateScratch.data(), stateBuffer.data() + kHeader, _listStateScratch.size() );
        const SetupSnapshot& snapshot = _listSetupSnapshot[static_cast<size_t>( frame % RollbackSession::kHistorySize )];
        const bool           bSetup   = snapshot._frame == frame && snapshot._setup.has_value();
        if ( bSetup )
            *_pSetup = *snapshot._setup;
        // 서버의 상태를 받았는데 준비(차례 · 무대 · 캐릭터)가 다르면 판 바이트만으로는 고칠 수 없다.
        uint64 arrSetup[kSetupDigestCount] = {};
        computeSetupDigest( arrSetup );
        if ( Memory::compare( arrSetup, stateBuffer.data() + sizeof( frame ), sizeof( arrSetup ) ) != 0 )
        {
            _bFault = SW_TRUE;
            return;
        }
        // 준비가 끝난 판에서 준비 중인 프레임으로 돌아오면 판의 캐릭터도 돌려야 상태 바이트가 읽힌다.
        const bool bOpened = bSetup == false || _pSetup->initializeMatch( *_pMatch );
        if ( bOpened == false || _pMatch->loadState( _listStateScratch ) == false )
        {
            _bFault = SW_TRUE; // 판은 그대로다(불러오기가 이유를 남겼다)
            return;
        }
        _nextFrame = frame;
        // 되감은 프레임 이후의 알림은 다시 돌린 프레임이 다시 만든다.
        size_t keptCount = 0;
        for ( size_t index = 0; index < _listHeldEvent.size(); ++index )
        {
            if ( _listHeldEvent[index]._frame >= frame )
                continue;
            if ( keptCount != index )
                _listHeldEvent[keptCount] = _listHeldEvent[index];
            ++keptCount;
        }
        _listHeldEvent.resize( keptCount );
    }

    void FightingRollbackSession::computeSetupDigest( uint64 ( &outDigest )[kSetupDigestCount] )
    {
        outDigest[0] = static_cast<uint64>( _pSetup->computeTurnKey() );
        outDigest[1] = static_cast<uint64>( _pSetup->_pickedStage.getHash() );
        outDigest[2] = static_cast<uint64>( _pSetup->_arrPickedID[0].getHash() );
        outDigest[3] = static_cast<uint64>( _pSetup->_arrPickedID[1].getHash() );
        outDigest[4] = static_cast<uint64>( _pSetup->_arrPickedStyle[0].getHash() );
        outDigest[5] = static_cast<uint64>( _pSetup->_arrPickedStyle[1].getHash() );
    }

    void FightingRollbackSession::advanceFrame( const vector<uint8>& listInput, bool /*bResimulating*/ )
    {
        // 소리 · 이펙트는 알림이 확정된 뒤에만 내므로 다시 돌린 프레임도 같게 돈다
        if ( _pSetup->isActive() )
        {
            advanceSetup( listInput );
            ++_nextFrame;
            return;
        }
        // 준비가 끝난 직후의 프레임에는 준비 입력이 아직 남아 올 수 있다 — 누름 없는 중립으로 읽는다.
        _listInputScratch = listInput;
        for ( uint8& byte : _listInputScratch )
        {
            if ( ( byte & kDraftMark ) == kDraftMark )
                byte = FightingMatch::encodeInput( InputFrame{} );
        }
        _pMatch->advanceFrame( _listInputScratch );
        _listPolled.clear();
        _pMatch->pollEvents( _listPolled );
        for ( const FightingEvent& event : _listPolled )
        {
            HeldEvent held;
            held._frame = _nextFrame;
            held._event = event;
            _listHeldEvent.push_back( held );
        }
        ++_nextFrame;
    }

    void FightingRollbackSession::advanceSetup( const vector<uint8>& listInput )
    {
        for ( int32 player = 0; player < kPlayerCount && player < static_cast<int32>( listInput.size() ); ++player )
        {
            const uint8 byte = listInput[static_cast<size_t>( player )];
            if ( ( byte & kDraftMark ) != kDraftMark )
                continue;
            const vector<hashed_string>& listChoice = _pSetup->getChoices();
            const int32                  choice     = ( byte & kDraftChoiceMask ) - 1;
            const bool                   bInRange   = 0 <= choice && choice < static_cast<int32>( listChoice.size() );
            if ( bInRange )
                (void)_pSetup->submit( player, listChoice[static_cast<size_t>( choice )] ); // 차례가 아닌 입력(예측 · 늦은 입력)은 거절된다
        }
        if ( _pSetup->update( _stepSeconds ) && _pSetup->initializeMatch( *_pMatch ) == false )
            _bFault = SW_TRUE;
    }
} // namespace sw
