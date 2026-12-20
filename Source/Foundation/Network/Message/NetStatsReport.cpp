#include "pch.h"

#include "Foundation/Network/Message/NetStatsReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        struct NetStatsReportInternal
        {
            /** @brief 실수 필드의 소수점 아래 자릿수입니다(고정 소수점 — 큰 바이트 값이 지수 표기로 나가지 않게). */
            static constexpr int32 kFractionDigits = 2;
            /** @brief 복제 셈 칸의 키입니다. 줄 길이 상한 안에서만 담는 칸이라 쓰기는 `makeLine` 의 꼬리가 한다(`appendReplicas`). */
            static constexpr string_view kReplicasKey = "replicas";
            /** @brief 잘림 표시 칸의 키입니다(`DebugReplyLine::kTruncatedMarker` 의 ` ` · `=` 사이). 쓰기는 `DebugReplyLine::makeCapped` 가 한다. */
            static constexpr string_view kTruncatedKey = string_view( DebugReplyLine::kTruncatedMarker ).substr( 1, string_view( DebugReplyLine::kTruncatedMarker ).size() - 2 );

            using Field = DebugReplyLine::Field<NetStatsReport>;

            static void appendValue( string& inoutText, int32 value ) { StringUtil::appendNumber( inoutText, value ); }
            static void appendValue( string& inoutText, uint64 value ) { StringUtil::appendNumber( inoutText, value ); }
            static void appendValue( string& inoutText, float32 value ) { StringUtil::appendNumber( inoutText, value, kFractionDigits ); }

            /** @brief `<종류>:<수>:<바이트>,…` 를 붙입니다. */
            static void appendValue( string& inoutText, const vector<NetStatsKindEntry>& listEntry )
            {
                for ( size_t index = 0; index < listEntry.size(); ++index )
                {
                    const NetStatsKindEntry& entry = listEntry[index];
                    if ( index > 0 )
                        inoutText += ',';
                    StringBuilder<constant::buffer::kMax256> textPart;
                    textPart.appendFormat( "%#:%#:%#", static_cast<int32>( entry._kind ), entry._messageCount, entry._byteCount );
                    inoutText += textPart.c_str();
                }
            }

            [[nodiscard]] static bool parseValue( string_view text, int32& outValue ) { return StringUtil::parseInt( text, outValue ); }
            [[nodiscard]] static bool parseValue( string_view text, uint64& outValue ) { return StringUtil::parseUint64( text, outValue ); }
            [[nodiscard]] static bool parseValue( string_view text, float32& outValue ) { return StringUtil::parseFloat( text, outValue ); }
            [[nodiscard]] static bool parseValue( string_view text, vector<NetStatsKindEntry>& outListEntry ) { return tryParseKinds( text, outListEntry ); }
            [[nodiscard]] static bool parseValue( string_view text, vector<NetStatsReplicaEntry>& outListEntry ) { return tryParseReplicas( text, outListEntry ); }

            template <auto TMember>
            static void appendMember( string& inoutText, const NetStatsReport& report )
            {
                appendValue( inoutText, report.*TMember );
            }

            template <auto TMember>
            [[nodiscard]] static bool parseMember( string_view text, NetStatsReport& outReport )
            {
                return parseValue( text, outReport.*TMember );
            }

            static bool isLargerKind( const NetStatsKindEntry& left, const NetStatsKindEntry& right )
            {
                if ( left._byteCount != right._byteCount )
                    return left._byteCount > right._byteCount;
                return left._kind < right._kind;
            }

            /** @brief `<머리>:<수>:<바이트>` 하나를 머리 글과 두 수로 나눕니다(종류 칸 · 복제 칸이 같은 꼴이다). 콜론이 둘이 아니거나 수가 아니면 false 입니다. */
            [[nodiscard]] static bool tryParseCountedItem( string_view text, string_view& outHead, uint64& outCount, uint64& outBytes )
            {
                const size_t firstColon  = text.find( ':' );
                const size_t secondColon = firstColon == string_view::npos ? string_view::npos : text.find( ':', firstColon + 1 );
                if ( secondColon == string_view::npos )
                    return false;
                outHead = text.substr( 0, firstColon );
                return StringUtil::parseUint64( text.substr( firstColon + 1, secondColon - firstColon - 1 ), outCount ) && StringUtil::parseUint64( text.substr( secondColon + 1 ), outBytes );
            }

            /** @brief `<종류>:<수>:<바이트>` 하나를 읽습니다. */
            [[nodiscard]] static bool tryParseKindEntry( string_view text, NetStatsKindEntry& outEntry )
            {
                string_view kindText;
                int32       kind          = 0;
                const bool  bValid        = tryParseCountedItem( text, kindText, outEntry._messageCount, outEntry._byteCount ) && StringUtil::parseInt( kindText, kind );
                const bool  bInvalidEntry = bValid == false || kind < 0 || NetMessageKindStatsTable::kKindCount <= kind;
                if ( bInvalidEntry )
                    return false;
                outEntry._kind = static_cast<uint8>( kind );
                return true;
            }

            [[nodiscard]] static bool tryParseKinds( string_view value, vector<NetStatsKindEntry>& outListKindEntry )
            {
                bool bValid = true;
                StringUtil::forEachToken( value, ",", [&outListKindEntry, &bValid]( string_view token ) -> bool
                {
                    NetStatsKindEntry entry;
                    bValid = tryParseKindEntry( token, entry );
                    if ( bValid )
                        outListKindEntry.push_back( entry );
                    return bValid;
                } );
                return bValid;
            }

            /** @brief 셈 표에서 바이트가 큰 종류 `kMaxKindEntry` 개로 목록을 채웁니다. 한 번도 세지 않은 종류는 뺍니다. */
            static void populateEntries( const NetMessageKindStatsTable& stats, vector<NetStatsKindEntry>& outListEntry )
            {
                outListEntry.clear();
                for ( int32 kind = 0; kind < NetMessageKindStatsTable::kKindCount; ++kind )
                {
                    const NetMessageKindStats& entry = stats.get( static_cast<uint8>( kind ) );
                    if ( entry._messageCount == 0 )
                        continue;
                    outListEntry.push_back( NetStatsKindEntry{ entry, static_cast<uint8>( kind ) } );
                }
                VectorUtil::sort( outListEntry, &isLargerKind );
                if ( outListEntry.size() > static_cast<size_t>( NetStatsReport::kMaxKindEntry ) )
                    outListEntry.resize( static_cast<size_t>( NetStatsReport::kMaxKindEntry ) );
            }

            /**
             * @brief ` replicas=<이름>:<수>:<바이트>,…` 를 붙입니다. 이름이 형식에 맞지 않는 항목은 싣지 않습니다(줄 구분자를 깨지 않게).
             * @details 줄이 @p maxBytes 를 넘지 않게 항목을 앞에서부터 담고, 담지 못한 항목이 있으면 true 를 반환합니다(부른 쪽이 잘림 표시를 붙인다).
             */
            [[nodiscard]] static bool appendReplicas( string& inoutText, const vector<NetStatsReplicaEntry>& listEntry, size_t maxBytes )
            {
                inoutText += ' ';
                inoutText += kReplicasKey;
                inoutText += '=';
                bool bFirst   = true;
                bool bDropped = false;
                for ( const NetStatsReplicaEntry& entry : listEntry )
                {
                    if ( NetStatsReport::isValidReplicaName( entry._name ) == false )
                        continue;
                    StringBuilder<constant::buffer::kMax256> itemBuilder;
                    itemBuilder.appendFormat( "%#:%#:%#", entry._name, entry._updateCount, entry._byteCount );
                    const string item = itemBuilder.toString();
                    if ( inoutText.size() + ( bFirst ? 0u : 1u ) + item.size() > maxBytes )
                    {
                        bDropped = true;
                        continue;
                    }
                    if ( bFirst == false )
                        inoutText += ',';
                    bFirst = false;
                    inoutText += item;
                }
                return bDropped;
            }

            [[nodiscard]] static bool tryParseReplicas( string_view value, vector<NetStatsReplicaEntry>& outListEntry )
            {
                bool bValid = true;
                StringUtil::forEachToken( value, ",", [&outListEntry, &bValid]( string_view token ) -> bool
                {
                    string_view          name;
                    NetStatsReplicaEntry entry;
                    bValid = tryParseCountedItem( token, name, entry._updateCount, entry._byteCount ) && NetStatsReport::isValidReplicaName( name );
                    if ( bValid )
                    {
                        entry._name = string( name );
                        outListEntry.push_back( std::move( entry ) );
                    }
                    return bValid;
                } );
                return bValid;
            }
        };

        /** @brief 줄의 칸 표입니다. `makeLine` 이 이 차례로 쓰고 `tryParseLine` 이 키로 찾는다. */
        constexpr NetStatsReportInternal::Field kArrStatsField[] = {
            {                        "connections",        &NetStatsReportInternal::appendMember<&NetStatsReport::_connectionCount>,        &NetStatsReportInternal::parseMember<&NetStatsReport::_connectionCount>},
            {                        "sentPackets",        &NetStatsReportInternal::appendMember<&NetStatsReport::_sentPacketCount>,        &NetStatsReportInternal::parseMember<&NetStatsReport::_sentPacketCount>},
            {                    "receivedPackets",    &NetStatsReportInternal::appendMember<&NetStatsReport::_receivedPacketCount>,    &NetStatsReportInternal::parseMember<&NetStatsReport::_receivedPacketCount>},
            {                             "resent",     &NetStatsReportInternal::appendMember<&NetStatsReport::_resentMessageCount>,     &NetStatsReportInternal::parseMember<&NetStatsReport::_resentMessageCount>},
            {                            "sentBps",     &NetStatsReportInternal::appendMember<&NetStatsReport::_sentBytesPerSecond>,     &NetStatsReportInternal::parseMember<&NetStatsReport::_sentBytesPerSecond>},
            {                        "receivedBps", &NetStatsReportInternal::appendMember<&NetStatsReport::_receivedBytesPerSecond>, &NetStatsReportInternal::parseMember<&NetStatsReport::_receivedBytesPerSecond>},
            {                              "rttMs",        &NetStatsReportInternal::appendMember<&NetStatsReport::_rttMilliseconds>,        &NetStatsReportInternal::parseMember<&NetStatsReport::_rttMilliseconds>},
            {                        "lossPercent",            &NetStatsReportInternal::appendMember<&NetStatsReport::_lossPercent>,            &NetStatsReportInternal::parseMember<&NetStatsReport::_lossPercent>},
            {                              "kinds",          &NetStatsReportInternal::appendMember<&NetStatsReport::_listKindEntry>,          &NetStatsReportInternal::parseMember<&NetStatsReport::_listKindEntry>},
            {                          "sentKinds",      &NetStatsReportInternal::appendMember<&NetStatsReport::_listSentKindEntry>,      &NetStatsReportInternal::parseMember<&NetStatsReport::_listSentKindEntry>},
            { NetStatsReportInternal::kReplicasKey,                                                                         nullptr,       &NetStatsReportInternal::parseMember<&NetStatsReport::_listReplicaEntry>},
            {NetStatsReportInternal::kTruncatedKey,                                                                         nullptr,     &NetStatsReportInternal::parseMember<&NetStatsReport::_truncatedLineBytes>},
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool NetStatsReport::isValidReplicaName( string_view name )
    {
        if ( name.empty() )
            return false;
        for ( const utf8 ch : name )
        {
            const bool bAllowed = ( 'a' <= ch && ch <= 'z' ) || ( '0' <= ch && ch <= '9' ) || ch == '_' || ch == '.' || ch == '-';
            if ( bAllowed == false )
                return false;
        }
        return true;
    }

    void NetStatsReport::populateKinds( const NetMessageKindStatsTable& receivedStats, const NetMessageKindStatsTable& sentStats )
    {
        NetStatsReportInternal::populateEntries( receivedStats, _listKindEntry );
        NetStatsReportInternal::populateEntries( sentStats, _listSentKindEntry );
    }

    string NetStatsReport::makeLine() const
    {
        string text{ kLinePrefix };
        DebugReplyLine::appendKeyValues( text, kArrStatsField, *this );
        // 종류 칸은 각 `kMaxKindEntry` 개라 머리는 상한에 한참 못 미친다. 길이가 열린 칸은 복제 셈(이름 길이 제한 없음)뿐이라 거기서만 줄인다.
        return DebugReplyLine::makeCapped( std::move( text ), [this]( string& inoutText, size_t maxBytes )
        {
            (void)NetStatsReportInternal::appendReplicas( inoutText, _listReplicaEntry, maxBytes );
        } );
    }

    bool NetStatsReport::tryParseLine( string_view line, NetStatsReport& outReport )
    {
        return DebugReplyLine::tryParseKeyValues( line, kLinePrefix, kArrStatsField, outReport );
    }
} // namespace sw
