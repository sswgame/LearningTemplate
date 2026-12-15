#include "pch.h"

#include "Core/Log/ParsedLogLine.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

namespace sw
{
    namespace
    {
        struct LogLineFormatInternal
        {
            static constexpr auto kArrLevelLabel = makeKeyedEnumTable<LogLevel, const utf8*>( {
                {  LogLevel::Error,   "Error"},
                {LogLevel::Warning, "Warning"},
                {   LogLevel::Info,    "Info"},
                {  LogLevel::Trace,   "Trace"},
            } );
            /** @brief 머리와 본문을 가르는 글입니다(`AsyncLogBackend` 의 `- `). */
            static constexpr string_view kMessageSeparator = "- ";
        };
    } // namespace

    const utf8* ParsedLogLine::getLevelLabel( LogLevel level )
    {
        return LogLineFormatInternal::kArrLevelLabel[level];
    }

    bool ParsedLogLine::tryParse( string_view line, ParsedLogLine& outLine )
    {
        // 머리 줄만 칸 0 에서 시작한다. 본문의 이어지는 줄과 소스 위치 줄(` -> 파일:줄`)은 공백으로 시작한다 — 본문에 든 `[…] [Error] - ` 를 머리로 읽지 않는다.
        if ( line.empty() || line.front() == ' ' )
            return false;
        // 머리의 수준 칸 `[수준] ` 은 줄에서 가장 앞에 나오는 것이다(본문에도 같은 글이 있을 수 있다).
        size_t levelEnd = string_view::npos;
        for ( const LogLevel level : EnumRange<LogLevel>{} )
        {
            fixed_string<constant::buffer::kMax32> label;
            label.assignFormatTruncated( "[%#] ", LogLineFormatInternal::kArrLevelLabel[level] );
            const size_t found     = line.find( label.view() );
            const bool   bEarliest = levelEnd == string_view::npos || found + label.size() < levelEnd;
            if ( found != string_view::npos && bEarliest )
            {
                levelEnd       = found + label.size();
                outLine._level = level;
            }
        }
        if ( levelEnd == string_view::npos )
            return false;
        const size_t separator = line.find( LogLineFormatInternal::kMessageSeparator, levelEnd );
        if ( separator == string_view::npos )
            return false;
        // id 꼬리표 `[id:영역.사건] ` 는 구분 뒤 본문 맨 앞에 붙는다(`AsyncLogBackend::formatLine`).
        string_view body = line.substr( separator + LogLineFormatInternal::kMessageSeparator.size() );
        outLine._id      = string_view{};
        if ( body.substr( 0, LogIDTag::kOpenLength ) == LogIDTag::kOpen )
        {
            const size_t idClose = body.find( LogIDTag::kClose, LogIDTag::kOpenLength );
            if ( idClose != string_view::npos )
            {
                outLine._id = body.substr( LogIDTag::kOpenLength, idClose - LogIDTag::kOpenLength );
                body        = body.substr( idClose + LogIDTag::kCloseLength );
            }
        }
        outLine._message = body;
        return true;
    }
} // namespace sw
