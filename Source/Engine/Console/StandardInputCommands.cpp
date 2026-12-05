#include "pch.h"

#include "Engine/Console/StandardInputCommands.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/StandardInputReader.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    StandardInputCommands::StandardInputCommands()
        : _reader{ nullptr }
        , _listLine{}
    {
    }

    StandardInputCommands::~StandardInputCommands() = default;

    void StandardInputCommands::start()
    {
        if ( _reader != nullptr )
            return;
        _reader = make_unique<StandardInputReader>();
        _reader->start();
    }

    void StandardInputCommands::stop()
    {
        _reader.reset(); // 읽기 스레드를 멈추고 기다린다
        vector<string>{}.swap( _listLine );
    }

    bool StandardInputCommands::poll( const StandardInputCommandDelegate& onCommand )
    {
        if ( _reader == nullptr )
            return false;
        _reader->pollLines( _listLine );
        return dispatchLines( _listLine, onCommand );
    }

    bool StandardInputCommands::dispatchLines( vector<string>& inoutListLine, const StandardInputCommandDelegate& onCommand )
    {
        if ( inoutListLine.size() > kMaxPendingLines )
        {
            SW_LOG_WARNING_ID( "StandardInput.LinesDropped", "Standard input: %# lines are waiting - dropped the newest %#", inoutListLine.size(), inoutListLine.size() - kMaxPendingLines );
            inoutListLine.erase( inoutListLine.begin() + static_cast<ptrdiff_t>( kMaxPendingLines ), inoutListLine.end() );
        }
        const size_t lineCount      = MathUtil::min( inoutListLine.size(), kMaxLinesPerPoll );
        size_t       handledCount   = 0;
        bool         bQuitRequested = false;
        while ( handledCount < lineCount && bQuitRequested == false )
        {
            const string& line = inoutListLine[handledCount];
            ++handledCount;
            if ( line.size() > kMaxLineBytes )
            {
                SW_LOG_WARNING_ID( "StandardInput.LineTooLong", "Standard input: a %#-byte line is longer than %# bytes - not run", line.size(), kMaxLineBytes );
                continue;
            }
            const string_view command = StringUtil::trim( line );
            bQuitRequested            = command == "quit" || command == "stop";
            if ( bQuitRequested )
                SW_LOG_INFO_ID( "App.QuitRequested", "Quit requested on standard input" );
            else if ( command.empty() == false && onCommand.isBound() )
                onCommand( command );
        }
        if ( bQuitRequested && handledCount < inoutListLine.size() )
        {
            SW_LOG_WARNING_ID( "StandardInput.LinesAfterQuit", "Standard input: %# lines after quit are not run", inoutListLine.size() - handledCount );
            handledCount = inoutListLine.size();
        }
        inoutListLine.erase( inoutListLine.begin(), inoutListLine.begin() + static_cast<ptrdiff_t>( handledCount ) );
        return bQuitRequested;
    }
} // namespace sw
