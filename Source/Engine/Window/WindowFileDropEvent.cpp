#include "pch.h"

#include "Engine/Window/WindowFileDropEvent.h"

#include "Core/Encoding/PercentUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct WindowFileDropUtilInternal
        {
            /** @brief `file://` URI 한 줄을 경로로 풉니다. 받지 않는 줄이면 false 입니다. */
            static bool decodeFileURI( string_view line, string& outPath )
            {
                static constexpr string_view kScheme        = "file://";
                static constexpr string_view kLocalhostHost = "localhost";
                if ( line.size() < kScheme.size() || line.substr( 0, kScheme.size() ) != kScheme )
                    return false;
                string_view rest = line.substr( kScheme.size() );
                if ( rest.size() >= kLocalhostHost.size() && rest.substr( 0, kLocalhostHost.size() ) == kLocalhostHost )
                    rest.remove_prefix( kLocalhostHost.size() );
                if ( rest.empty() || rest.front() != '/' )
                    return false; // 다른 호스트의 파일은 받지 않는다
                if ( PercentUtil::decode( rest, outPath ) == false )
                    return false;
                if ( outPath.find( '\0' ) != string::npos )
                    return false; // 날 NUL 도 `%00` 도 경로 가운데에서 뒤를 자르는 공격이다
                return outPath.empty() == false;
            }
        };
    } // namespace

    uint32 WindowFileDropEvent::parseURIList( string_view text, vector<string>& outListPath )
    {
        using Internal = WindowFileDropUtilInternal;
        uint32 rejected{ 0 };
        for ( string_view line : StringUtil::split( text, "\n" ) )
        {
            if ( line.empty() == false && line.back() == '\r' )
                line.remove_suffix( 1 );
            if ( line.empty() || line.front() == '#' )
                continue;
            string path;
            if ( Internal::decodeFileURI( line, path ) )
                outListPath.push_back( std::move( path ) );
            else
                ++rejected;
        }
        return rejected;
    }
} // namespace sw
