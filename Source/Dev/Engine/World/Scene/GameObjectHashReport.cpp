#include "pch.h"

#include "Dev/Engine/World/Scene/GameObjectHashReport.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Scene/GameObjectHash.h"

namespace sw
{
    namespace
    {
        struct GameObjectHashReportInternal
        {
            static constexpr int32 kLastControlByte = 0x20; ///< 공백과 그 아래 바이트는 퍼센트로 적는다
            static constexpr int32 kDeleteByte      = 0x7F;
            static constexpr int32 kHashTextSize    = 16; ///< 64 비트 해시의 16진 글자 수

            /** @brief 이름에서 그대로 둘 글자입니다. 줄 구분 · 로그 꼬리 구분에 쓰는 글자와 제어 문자, '%' 자신은 `%XX` 로 쓴다(사람이 읽는 줄이라 그 밖은 남긴다). */
            static bool isKeptNameChar( utf8 ch )
            {
                return ( ch == '%' || ch == ',' || ch == ':' || static_cast<uint8>( ch ) <= kLastControlByte || static_cast<uint8>( ch ) == kDeleteByte ) == false;
            }
        };
    } // namespace

    void GameObjectHashReport::writeObjectReport( const vector<GameObjectHash>& listObject, string& outText )
    {
        for ( const GameObjectHash& object : listObject )
        {
            HexUtil::appendUint64( outText, object._hash );
            outText += ' ';
            outText += object._name;
            outText += '\n';
        }
    }

    bool GameObjectHashReport::parseObjectReport( string_view text, vector<GameObjectHash>& outListObject )
    {
        outListObject.clear();
        bool bValid = true;
        StringUtil::forEachLine( text, [&outListObject, &bValid]( const string_view line )
        {
            if ( line.empty() )
                return true;
            GameObjectHash object;
            bValid = line.size() > GameObjectHashReportInternal::kHashTextSize + 1 && line[GameObjectHashReportInternal::kHashTextSize] == ' ' && Hash::tryParseText( line.substr( 0, GameObjectHashReportInternal::kHashTextSize ), object._hash );
            if ( bValid )
            {
                object._name = string( line.substr( GameObjectHashReportInternal::kHashTextSize + 1 ) );
                outListObject.push_back( std::move( object ) );
            }
            return bValid;
        } );
        if ( bValid == false )
            outListObject.clear();
        return bValid;
    }

    void GameObjectHashReport::writeTickedObjectReport( uint64 tick, const vector<GameObjectHash>& listObject, string& outText )
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "tick %#\n", tick );
        outText = textBuilder.toString();
        writeObjectReport( listObject, outText );
    }

    bool GameObjectHashReport::parseTickedObjectReport( string_view text, uint64& outTick, vector<GameObjectHash>& outListObject )
    {
        outListObject.clear();
        constexpr string_view kPrefix = "tick ";
        size_t                cursor{ 0 };
        string_view           tickLine;
        if ( StringUtil::takeLine( text, cursor, tickLine ) == false || tickLine.substr( 0, kPrefix.size() ) != kPrefix )
            return false;
        uint64 tick = 0;
        if ( StringUtil::parseUint64( tickLine.substr( kPrefix.size() ), tick ) == false )
            return false;
        if ( parseObjectReport( text.substr( cursor < text.size() ? cursor : text.size() ), outListObject ) == false )
            return false;
        outTick = tick;
        return true;
    }

    bool GameObjectHashReport::writeObjectReportLine( uint64 tick, const vector<GameObjectHash>& listObject, string& outLine )
    {
        outLine = kObjectReportLinePrefix;
        outLine += ' ';
        StringUtil::appendNumber( outLine, tick );
        outLine += ' ';
        if ( listObject.empty() )
        {
            outLine += '-';
            return true;
        }
        for ( size_t index = 0; index < listObject.size(); ++index )
        {
            if ( index > 0 )
                outLine += ',';
            HexUtil::appendUint64( outLine, listObject[index]._hash );
            outLine += ':';
            PercentUtil::appendEncoded( outLine, listObject[index]._name, &GameObjectHashReportInternal::isKeptNameChar );
        }
        if ( DebugReplyLine::canFit( outLine.size() ) == false )
        {
            SW_LOG_ERROR_ID( "State.ReportLineTooLong", "SceneStateHash: the object report line is %# bytes for %# objects, over the %# byte line limit - not written", outLine.size(), listObject.size(), DebugReplyLine::kMaxBytes );
            outLine.clear();
            return false;
        }
        return true;
    }

    bool GameObjectHashReport::tryParseObjectReportLine( string_view line, uint64& outTick, vector<GameObjectHash>& outListObject )
    {
        outListObject.clear();
        const size_t prefixAt = line.find( kObjectReportLinePrefix );
        if ( prefixAt == string_view::npos )
            return false;
        string_view  body    = StringUtil::trim( line.substr( prefixAt + string_view( kObjectReportLinePrefix ).size() ) );
        const size_t tickEnd = body.find( ' ' );
        uint64       tick    = 0;
        if ( tickEnd == string_view::npos || StringUtil::parseUint64( body.substr( 0, tickEnd ), tick ) == false )
            return false;
        body = StringUtil::trim( body.substr( tickEnd + 1 ) );
        body = body.substr( 0, body.find_first_of( " \t" ) ); // 로그 꼬리는 읽지 않는다
        if ( DebugReplyLine::canFit( static_cast<size_t>( body.data() + body.size() - ( line.data() + prefixAt ) ) ) == false )
            return false; // 쓰는 쪽이 만들 수 없는 길이 — 잘린 줄이거나 다른 글이다
        if ( body != "-" )
        {
            for ( const string_view item : StringUtil::split( body, "," ) )
            {
                const size_t   colon = item.find( ':' );
                GameObjectHash object;
                const bool     bHasHash = colon == GameObjectHashReportInternal::kHashTextSize && Hash::tryParseText( item.substr( 0, colon ), object._hash );
                const bool     bHasName = bHasHash && colon + 1 < item.size() && PercentUtil::decode( item.substr( colon + 1 ), object._name );
                if ( bHasName == false )
                {
                    outListObject.clear();
                    return false;
                }
                outListObject.push_back( std::move( object ) );
            }
        }
        outTick = tick;
        return true;
    }
} // namespace sw
