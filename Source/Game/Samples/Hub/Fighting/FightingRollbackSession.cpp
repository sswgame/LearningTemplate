#include "pch.h"

#include "Game/Samples/Hub/Fighting/FightingRollbackSession.h"

#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Scene/SceneObjectHash.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    FightingRollbackSession::FightingRollbackSession()
        : _session{}
        , _link{}
        , _listHeldEvent{}
        , _listPolled{}
        , _listStateScratch{}
        , _pMatch{ nullptr }
        , _nextFrame{ 0 }
        , _bFault{ SW_FALSE }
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
        StateHashHistorySubsystem* const pHistory = game::findSubsystem<StateHashHistorySubsystem>();
        if ( pHistory != nullptr && pHistory->isRecording() )
            _hashSubscription = pHistory->registerChannel( "rollback", &_session.getStateHashProvider() );
        SW_LOG_INFO_ID( "FightingRollback.Opened", "[Fighting] rollback match - you are player %# (%#)", localPlayer, localPlayer == 0 ? "host, left" : "client, right" );
        return true;
    }

    void FightingRollbackSession::close()
    {
        _link.close();
        _hashSubscription.reset();
        _pMatch    = nullptr;
        _nextFrame = 0;
        _bFault    = SW_FALSE;
        _listHeldEvent.clear();
    }

    bool FightingRollbackSession::releaseLostSession()
    {
        return _link.releaseLost( _session.getMatchID(), _bFault != SW_FALSE, [this]()
        { close(); } );
    }

    bool FightingRollbackSession::advance( FightingMatch& match, const InputFrame& localInput )
    {
        if ( isActive() == false || _link.isPeerInWorld( _session.getMatchID() ) == false )
            return false;
        _pMatch              = &match;
        const bool bAdvanced = _session.advanceFrame( FightingMatch::encodeInput( localInput ) );
        _pMatch              = nullptr;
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
                _listHeldEvent[keptCount] = std::move( _listHeldEvent[index] );
            ++keptCount;
        }
        _listHeldEvent.resize( keptCount );
    }

    void FightingRollbackSession::saveState( vector<uint8>& outStateBuffer )
    {
        _pMatch->saveState( _listStateScratch ); // 저장하지 못하면 빈 바이트다(`loadState` 가 거절한다)
        outStateBuffer.resize( sizeof( int32 ) + _listStateScratch.size() );
        Memory::copy( outStateBuffer.data(), &_nextFrame, sizeof( int32 ) );
        if ( _listStateScratch.empty() == false )
            Memory::copy( outStateBuffer.data() + sizeof( int32 ), _listStateScratch.data(), _listStateScratch.size() );
    }

    void FightingRollbackSession::loadState( const vector<uint8>& stateBuffer )
    {
        int32 frame = 0;
        if ( stateBuffer.size() <= sizeof( frame ) )
        {
            _bFault = SW_TRUE; // 저장 때 판 바이트를 쓰지 못했다 - 이 판은 되감을 수 없다
            return;
        }
        Memory::copy( &frame, stateBuffer.data(), sizeof( frame ) );
        _listStateScratch.resize( stateBuffer.size() - sizeof( frame ) );
        Memory::copy( _listStateScratch.data(), stateBuffer.data() + sizeof( frame ), _listStateScratch.size() );
        if ( _pMatch->loadState( _listStateScratch ) == false )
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
                _listHeldEvent[keptCount] = std::move( _listHeldEvent[index] );
            ++keptCount;
        }
        _listHeldEvent.resize( keptCount );
    }

    void FightingRollbackSession::advanceFrame( const vector<uint8>& listInput, bool /*bResimulating*/ )
    {
        // 소리 · 이펙트는 알림이 확정된 뒤에만 내므로 다시 돌린 프레임도 같게 돈다
        _pMatch->advanceFrame( listInput );
        _listPolled.clear();
        _pMatch->pollEvents( _listPolled );
        for ( const FightingEvent& event : _listPolled )
        {
            HeldEvent held;
            held._frame = _nextFrame;
            held._event = event;
            _listHeldEvent.push_back( std::move( held ) );
        }
        ++_nextFrame;
    }
} // namespace sw
