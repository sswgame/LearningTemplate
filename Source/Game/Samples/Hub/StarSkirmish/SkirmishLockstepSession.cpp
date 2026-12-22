#include "pch.h"

#include "Game/Samples/Hub/StarSkirmish/SkirmishLockstepSession.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/SkirmishMatch.h"

namespace sw
{
    SkirmishLockstepSession::SkirmishLockstepSession()
        : _session{}
        , _link{}
        , _listLocalCommand{}
        , _listPendingInput{}
        , _listTickInput{}
        , _listDecoded{}
        , _accumulator{ 0.0f }
        , _arrAppliedCount{ 0, 0 }
        , _bPendingInput{ SW_FALSE }
        , _bReportedDesync{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SkirmishLockstepSession::~SkirmishLockstepSession()
    {
        close();
    }

    bool SkirmishLockstepSession::open()
    {
        close();
        if ( _link.attach( _session ) == false )
            return false;
        if ( _link.isAttached() == false )
            return true; // 혼자 하는 판이다
        LockstepDesc config;
        config._matchID            = _link.getWorldGeneration();
        config._bMatchFollowsWorld = true;
        const int32 localPlayer    = _link.getLocalPlayer();
        if ( _session.initialize( &_link.getPeers(), kPlayerCount, localPlayer, config ) == false )
        {
            _link.close();
            return false; // 까닭은 세션이 남겼다
        }
        SW_LOG_INFO_ID( "SkirmishLockstep.Opened", "[Skirmish] lockstep match - you are player %# (%#)", localPlayer, localPlayer == 0 ? "host, blue" : "client, red" );
        return true;
    }

    void SkirmishLockstepSession::close()
    {
        _link.close();
        _accumulator        = 0.0f;
        _arrAppliedCount[0] = 0;
        _arrAppliedCount[1] = 0;
        _bPendingInput      = SW_FALSE;
        _bReportedDesync    = SW_FALSE;
        _listLocalCommand.clear();
        _listPendingInput.clear();
    }

    bool SkirmishLockstepSession::releaseLostSession()
    {
        return _link.releaseLost( _session.getMatchID(), _bReportedDesync != SW_FALSE, [this]()
        { close(); } );
    }

    bool SkirmishLockstepSession::queueCommand( RTSCommand&& command )
    {
        if ( isActive() == false )
            return false;
        _listLocalCommand.push_back( std::move( command ) );
        return true;
    }

    int32 SkirmishLockstepSession::getAppliedCommandCount( int32 player ) const
    {
        return 0 <= player && player < kPlayerCount ? _arrAppliedCount[player] : 0;
    }

    void SkirmishLockstepSession::takeStepInput()
    {
        // 상대를 기다리는 동안 명령이 쌓여 입력 상한을 넘으면 `submitLocalInput` 이 늘 거절해 판이 멈춘다 — 들어가는 만큼만 싣고 나머지는 다음 걸음이 싣는다.
        // 명령 하나는 상한 안에 든다(`RTSCommand::kMaxUnitCount`).
        vector<RTSCommand> listStep = _listLocalCommand;
        for ( ;; )
        {
            if ( RTSCommand::writeList( listStep, _listPendingInput ) == false )
            {
                _listPendingInput.clear(); // 못 쓴 명령은 버리고 빈 입력(명령 없음)을 낸다 — 상대가 거절할 바이트는 보내지 않는다(까닭은 쓰기가 남겼다)
                _listLocalCommand.clear();
                return;
            }
            if ( listStep.size() <= 1 || _listPendingInput.size() <= static_cast<size_t>( NetLockstepMessage::kMaxInputBytes ) )
                break;
            listStep.pop_back();
        }
        _listLocalCommand.erase( _listLocalCommand.begin(), _listLocalCommand.begin() + static_cast<ptrdiff_t>( listStep.size() ) );
    }

    int32 SkirmishLockstepSession::advance( float32 deltaTime, float32 step, SkirmishMatch& match )
    {
        if ( isActive() == false )
            return 0;
        // 걸음마다 입력 하나를 낸다. 상대가 판의 씬에 들어오기 전에는 내지 않는다 - 받을 쪽이 없는 입력은 사라지고 그 틱은 영영 모이지 않는다.
        _accumulator = MathUtil::min( _accumulator + deltaTime, step * static_cast<float32>( kMaxCatchUpSteps ) );
        while ( _link.isPeerInWorld( _session.getMatchID() ) && _accumulator >= step )
        {
            if ( _bPendingInput == SW_FALSE )
            {
                takeStepInput();
                _bPendingInput = SW_TRUE;
            }
            if ( _session.submitLocalInput( _listPendingInput ) == false )
                break; // 앞선 틱이 다 찼다(상대가 늦다) - 같은 입력을 다음 프레임에 다시 낸다
            _bPendingInput = SW_FALSE;
            _accumulator -= step;
        }
        int32 advancedCount = 0;
        while ( _session.tryAdvance( _listTickInput ) )
        {
            const uint32 tick = _session.getCurrentTick() - 1;
            for ( int32 player = 0; player < static_cast<int32>( _listTickInput.size() ); ++player )
            {
                if ( RTSCommand::readList( _listTickInput[static_cast<size_t>( player )], _listDecoded ) == false )
                {
                    // 같은 바이트가 모두에게 갔으므로 모두 같은 자리에서 버린다 - 판은 어긋나지 않는다.
                    SW_LOG_WARNING_ID( "SkirmishLockstep.InputUnreadable", "[Skirmish] lockstep input of player %# at tick %# is unreadable - dropped", player, tick );
                    continue;
                }
                for ( const RTSCommand& command : _listDecoded )
                {
                    _arrAppliedCount[player] += match.getWorld().applyCommand( player, command ) > 0 ? 1 : 0;
                }
            }
            match.update( StepSeconds{ step }, 1.0f ); // 락스텝 한 걸음
            if ( tick % kChecksumInterval == 0 )
                _session.reportChecksum( tick, match.computeChecksum() );
            ++advancedCount;
        }
        if ( _session.isDesynced() && _bReportedDesync == SW_FALSE )
        {
            _bReportedDesync = SW_TRUE;
            SW_LOG_ERROR_ID( "SkirmishLockstep.Desynced", "[Skirmish] lockstep desync at tick %# - the two players' matches differ", _session.getDesyncTick() );
        }
        return advancedCount;
    }
} // namespace sw
