#include "pch.h"

#include "Core/Log/Output/JSONLinesLogOutput.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Container/EnumArray.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct JSONLinesLogOutputInternal
        {
            static constexpr auto kArrLevelName = EnumArray<LogLevel, const utf8*>::makeKeyed( {
                {  LogLevel::Error,   "error"},
                {LogLevel::Warning, "warning"},
                {   LogLevel::Info,    "info"},
                {  LogLevel::Trace,   "trace"},
            } );

            /** @brief JSON 칸 이름 · 따옴표 · 숫자처럼 줄마다 붙는 고정 몫의 어림(바이트)입니다. 한 번 잡아 두면 줄 하나가 다시 할당하지 않는다. */
            static constexpr size_t kFixedFieldReserve = 256;

            static const utf8* findLevelName( LogLevel level ) { return level < LogLevel::Count ? kArrLevelName[level] : "info"; }

            /** @brief `"name":"escaped"` 칸을 쉼표와 함께 붙입니다. */
            static void appendTextField( string& outLine, const utf8* pName, string_view value )
            {
                outLine.append( ",\"" ).append( pName ).append( "\":\"" );
                StringUtil::appendJSONEscaped( outLine, value );
                outLine.append( "\"" );
            }

            /**
             * @brief 구조화 칸 없이 온 레코드(`_json` 이 빔)의 JSON 한 줄입니다. 백엔드가 이 장치를 알기 전에 만든 줄이다(장치를 달기 전에 큐에 든 줄).
             * @details 그 줄을 버리면 콘솔도 꺼진 뒤라(`enableJSONLinesOutput`) 표준 출력 어디에도 남지 않는다. 완성된 텍스트 줄을 `msg` 에 싣는다.
             */
            static string makeFormattedLine( const LogRecord& record )
            {
                const string_view text = StringUtil::trimEnd( record._formatted.view() ); // 줄 끝의 줄바꿈은 JSON 줄 끝이 단다
                string            line;
                line.reserve( text.size() + kFixedFieldReserve );
                line.append( "{\"level\":\"" ).append( findLevelName( record._level ) ).append( "\"" );
                appendTextField( line, "msg", text );
                line.append( "}\n" );
                return line;
            }
        };
    } // namespace

    JSONLinesLogOutput::JSONLinesLogOutput()
        : _mutex{}
    {
    }

    JSONLinesLogOutput::~JSONLinesLogOutput()
    {
        JSONLinesLogOutput::close();
    }

    void JSONLinesLogOutput::close()
    {
        scoped_lock<mutex> lock{ _mutex };
        (void)std::fflush( stdout );
    }

    void JSONLinesLogOutput::write( const LogRecord& record )
    {
        const string       fallbackLine = record._json.empty() ? JSONLinesLogOutputInternal::makeFormattedLine( record ) : string{};
        const utf8* const  pLine        = record._json.empty() ? fallbackLine.c_str() : record._json.c_str();
        scoped_lock<mutex> lock{ _mutex };
        (void)std::fputs( pLine, stdout );
        // 수집기가 줄을 바로 봐야 한다 — 서버는 어차피 줄마다 비운다(`ConsoleLogOutput::setFlushEveryLine`). 여기서는 오류만 확실히 비운다.
        if ( record._level == LogLevel::Error )
            (void)std::fflush( stdout );
    }

    void JSONLinesLogOutput::writeWithoutWaiting( const LogRecord& record )
    {
        // 구조화 칸이 빈 줄은 크래시 경로에서 힙을 부르지 않으려 버린다(장치를 단 직후 큐에 남은 줄만 그렇다).
        if ( record._json.empty() || _mutex.try_lock() == false )
            return;
        (void)std::fputs( record._json.c_str(), stdout );
        _mutex.unlock();
    }

    void JSONLinesLogOutput::flushWithoutWaiting()
    {
        if ( _mutex.try_lock() == false )
            return;
        (void)std::fflush( stdout );
        _mutex.unlock();
    }

    void JSONLinesLogOutput::appendLine( string& outLine, const JSONLogFields& params )
    {
        // 빈 글에 쓸 때만 한 번에 잡아 줄 하나가 칸마다 다시 할당하지 않게 한다(이스케이프로 는 몫은 고정 몫 어림이 덮는다).
        // 이미 찬 글에 `size() + n` 으로 꼭 맞게 잡으면 줄을 이어 붙일 때마다 통째로 옮겨 제곱이 된다 — 그때는 append 의 1.5 배 늘리기에 맡긴다.
        if ( outLine.empty() )
            outLine.reserve( params._message.size() + params._file.size() + params._time.size() + JSONLinesLogOutputInternal::kFixedFieldReserve );
        outLine.append( "{\"time\":\"" );
        StringUtil::appendJSONEscaped( outLine, params._time );
        outLine.append( "\",\"ts\":" );
        StringUtil::appendNumber( outLine, params._metadata._time.count() );
        outLine.append( ",\"seq\":" );
        StringUtil::appendNumber( outLine, params._metadata._sequence );
        outLine.append( ",\"thread\":" );
        StringUtil::appendNumber( outLine, params._metadata._threadID );
        outLine.append( ",\"level\":\"" ).append( JSONLinesLogOutputInternal::findLevelName( params._level ) ).append( "\"" );
        JSONLinesLogOutputInternal::appendTextField( outLine, "tag", params._tag );
        if ( params._metadata._bHasClock )
        {
            outLine.append( params._metadata._clock == LogClock::Frame ? ",\"frame\":" : ",\"tick\":" );
            StringUtil::appendNumber( outLine, params._metadata._clockNumber );
        }
        if ( params._metadata._context._traceID.isValid() )
        {
            outLine.append( ",\"trace\":\"" );
            HexUtil::appendUint64( outLine, params._metadata._context._traceID.getHigh() );
            HexUtil::appendUint64( outLine, params._metadata._context._traceID.getLow() );
            outLine.append( "\"" );
        }
        if ( params._metadata._context._principalID != 0 )
        {
            outLine.append( ",\"acct\":\"" );
            HexUtil::appendUint64( outLine, params._metadata._context._principalID );
            outLine.append( "\"" );
        }
        if ( params._id.empty() == false )
            JSONLinesLogOutputInternal::appendTextField( outLine, "id", params._id );
        JSONLinesLogOutputInternal::appendTextField( outLine, "msg", params._message );
        JSONLinesLogOutputInternal::appendTextField( outLine, "file", params._file );
        outLine.append( ",\"line\":" );
        StringUtil::appendNumber( outLine, params._line );
        outLine.append( "}\n" );
    }
} // namespace sw
