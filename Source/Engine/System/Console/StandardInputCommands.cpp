#include "pch.h"

#include "Engine/System/Console/StandardInputCommands.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/StandardInputReader.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 종료 명령(`quit` · `stop`, 앞뒤 공백 무시)인 줄인지 봅니다. */
        bool isQuitLine( string_view line )
        {
            const string_view command = StringUtil::trim( line );
            return command == "quit" || command == "stop";
        }
    } // namespace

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

    bool StandardInputCommands::poll( const ScopedMemoryTag& /*memoryScope*/, const StandardInputCommandDelegate& onCommand )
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
            // 넘친 뒤쪽에 든 종료 명령은 버리지 않고 남는 마지막 자리에 둔다. 버리면 출력이 넘친 뒤 운영 도구가 보낸 quit 이 사라져 호스트가 멈추지 않는다.
            const auto   quitIter  = std::find_if( inoutListLine.begin() + static_cast<ptrdiff_t>( kMaxPendingLines ), inoutListLine.end(), &isQuitLine );
            const bool   bKeepQuit = quitIter != inoutListLine.end();
            string       quitLine  = bKeepQuit ? std::move( *quitIter ) : string();
            const size_t keptCount = bKeepQuit ? kMaxPendingLines - 1 : kMaxPendingLines;
            SW_LOG_WARNING_ID( "StandardInput.LinesDropped", "Standard input: %# lines are waiting - dropped %# of them", inoutListLine.size(), inoutListLine.size() - kMaxPendingLines );
            inoutListLine.erase( inoutListLine.begin() + static_cast<ptrdiff_t>( keptCount ), inoutListLine.end() );
            if ( bKeepQuit )
                inoutListLine.push_back( std::move( quitLine ) );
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
            bQuitRequested            = isQuitLine( command );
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
