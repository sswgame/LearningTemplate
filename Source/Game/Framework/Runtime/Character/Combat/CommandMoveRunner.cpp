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

    bool CommandMoveRunner::setMoves( const MoveCatalog& moves )
    {
        _listMove.clear();
        _listCommand.clear();
        reset();
        const InputCommandParser parser;
        for ( const CommandMoveDef& move : moves.getAll() )
        {
            if ( move._command.empty() )
                continue;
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
        if ( _listMove.empty() )
        {
            SW_LOG_ERROR_ID( "CommandMove.NoMoves", "No move in the move table has a command - no command moves are used" );
            return false;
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
            const int32          index    = static_cast<int32>( pCommand - _listCommand.data() );
            const MoveFrameData& move     = _listMove[static_cast<size_t>( index )];
            const bool           bIdle    = _playing == CommandMoveRunnerInternal::kIdle;
            const bool           bCancels = bIdle == false && _timeline.canCancelInto( move );
            const bool           bAllowed = bIdle || bCancels;
            if ( bAllowed && _timeline.start( move ) )
            {
                _playing = index;
                _cancelCount += bCancels ? 1 : 0;
            }
        }
        const bool bActiveStarts = _playing != CommandMoveRunnerInternal::kIdle && _timeline.getFrame() == _timeline.getMove()._startup;
        return bActiveStarts ? optional<int32>{ _playing } : optional<int32>{};
    }
} // namespace sw
