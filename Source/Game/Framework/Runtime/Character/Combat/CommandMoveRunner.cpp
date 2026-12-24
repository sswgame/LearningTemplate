#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/CommandMoveRunner.h"

#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        struct CommandMoveRunnerInternal
        {
            static constexpr int32 kIdle = -1;

            static MoveFrameData makeFrameData( const CommandMoveDef& def )
            {
                MoveFrameData data;
                data._id       = def._id;
                data._startup  = def._startup;
                data._active   = def._active;
                data._recovery = def._recovery;
                if ( def._listCancelInto.empty() == false )
                {
                    MoveCancelWindow window;
                    window._listMoveID = def._listCancelInto;
                    window._fromFrame  = data.getLastActiveFrame() + 1;
                    window._toFrame    = data.getTotalFrames();
                    data._listCancel.push_back( window );
                }
                return data;
            }
        };
    } // namespace

    CommandMoveRunner::CommandMoveRunner()
        : _listMove{}
        , _listCommand{}
        , _buffer{}
        , _timeline{}
        , _playing{ CommandMoveRunnerInternal::kIdle }
        , _cancelCount{ 0 }
        , _heldButtons{ 0 }
    {
    }

    bool CommandMoveRunner::setMoves( const vector<CommandMoveDef>& listMove )
    {
        _listMove.clear();
        _listCommand.clear();
        reset();
        const InputCommandParser parser;
        for ( const CommandMoveDef& move : listMove )
        {
            InputCommand command;
            if ( parser.parse( move._command, command ) == false )
            {
                SW_LOG_ERROR_ID( "CommandMove.BadCommand", "Command move '%#' has an unreadable command '%#' - no command moves are used", move._id.c_str(), move._command.c_str() );
                _listMove.clear();
                _listCommand.clear();
                return false;
            }
            command._id = move._id;
            _listMove.push_back( move );
            _listCommand.push_back( command );
        }
        return true;
    }

    void CommandMoveRunner::reset()
    {
        _buffer.clear();
        _timeline.cancel();
        _playing     = CommandMoveRunnerInternal::kIdle;
        _cancelCount = 0;
        _heldButtons = 0;
    }

    const CommandMoveDef* CommandMoveRunner::getPlayingMove() const
    {
        return _playing == CommandMoveRunnerInternal::kIdle ? nullptr : &_listMove[static_cast<size_t>( _playing )];
    }

    optional<int32> CommandMoveRunner::step( const InputFrame& frame, int32 facing )
    {
        InputFrame held = frame;
        held._buttons   = static_cast<uint16>( frame._buttons | _heldButtons );
        _heldButtons    = frame._buttons;
        _buffer.push( held );
        if ( _playing != CommandMoveRunnerInternal::kIdle )
        {
            (void)_timeline.advanceFrame();
            if ( _timeline.getPhase() == MovePhase::Finished )
            {
                _timeline.cancel();
                _playing = CommandMoveRunnerInternal::kIdle;
            }
        }
        const InputCommand* pCommand = _buffer.findCompleted( _listCommand, facing );
        if ( pCommand != nullptr )
        {
            const int32 index    = static_cast<int32>( pCommand - _listCommand.data() );
            const bool  bIdle    = _playing == CommandMoveRunnerInternal::kIdle;
            const bool  bCancels = bIdle == false && _timeline.canCancelInto( pCommand->_id );
            const bool  bAllowed = bIdle || bCancels;
            if ( bAllowed && _timeline.start( CommandMoveRunnerInternal::makeFrameData( _listMove[static_cast<size_t>( index )] ) ) )
            {
                _playing = index;
                _cancelCount += bCancels ? 1 : 0;
            }
        }
        const bool bActiveStarts = _playing != CommandMoveRunnerInternal::kIdle && _timeline.getFrame() == _timeline.getMove()._startup;
        return bActiveStarts ? optional<int32>{ _playing } : optional<int32>{};
    }
} // namespace sw
