#include "pch.h"

#include "Foundation/Network/Message/NetStatsReport.h"

#include "Core/Algorithm/CompareUtil.h"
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
            /** @brief 복제 셈 칸의 키입니다. 줄 길이 상한 안에서만 담는 칸이라 쓰기는 `makeLine` 의 꼬리가 한다(`appendReplicas`). */
            static constexpr string_view kReplicasKey = "replicas";
            /** @brief 잘림 표시 칸의 키입니다(`DebugReplyLine::kTruncatedMarker` 의 ` ` · `=` 사이). 쓰기는 `DebugReplyLine::makeCapped` 가 한다. */
            static constexpr string_view kTruncatedKey = string_view( DebugReplyLine::kTruncatedMarker ).substr( 1, string_view( DebugReplyLine::kTruncatedMarker ).size() - 2 );

            using Field = DebugReplyLine::Field<NetStatsReport>;

            /** @brief `<종류>:<수>:<바이트>,…` 를 붙입니다. */
            template <auto TMember>
            static void appendTypes( string& inoutText, const NetStatsReport& report )
            {
                const vector<NetStatsTypeEntry>& listEntry = report.*TMember;
                for ( size_t index = 0; index < listEntry.size(); ++index )
                {
                    const NetStatsTypeEntry& entry = listEntry[index];
                    if ( index > 0 )
                        inoutText += ',';
                    StringBuilder<>::appendFormatTo( inoutText, "%#:%#:%#", static_cast<int32>( entry._type ), entry._messageCount, entry._byteCount );
                }
            }

            template <auto TMember>
            [[nodiscard]] static bool parseTypes( string_view text, NetStatsReport& outReport )
            {
                return tryParseTypes( text, outReport.*TMember );
            }

            [[nodiscard]] static bool parseReplicas( string_view text, NetStatsReport& outReport ) { return tryParseReplicas( text, outReport._listReplicaEntry ); }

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
            [[nodiscard]] static bool tryParseTypeEntry( string_view text, NetStatsTypeEntry& outEntry )
            {
                string_view typeText;
                int32       type          = 0;
                const bool  bValid        = tryParseCountedItem( text, typeText, outEntry._messageCount, outEntry._byteCount ) && StringUtil::parseInt( typeText, type );
                const bool  bInvalidEntry = bValid == false || type < 0 || NetMessageTypeStatsTable::kTypeCount <= type;
                if ( bInvalidEntry )
                    return false;
                outEntry._type = static_cast<uint8>( type );
                return true;
            }

            [[nodiscard]] static bool tryParseTypes( string_view value, vector<NetStatsTypeEntry>& outListTypeEntry )
            {
                bool bValid = true;
                StringUtil::forEachToken( value, ",", [&outListTypeEntry, &bValid]( string_view token ) -> bool
                {
                    NetStatsTypeEntry entry;
                    bValid = tryParseTypeEntry( token, entry );
                    if ( bValid )
                        outListTypeEntry.push_back( entry );
                    return bValid;
                } );
                return bValid;
            }

            /** @brief 셈 표에서 바이트가 큰 종류 `kMaxTypeEntry` 개로 목록을 채웁니다. 한 번도 세지 않은 종류는 뺍니다. */
            static void populateEntries( const NetMessageTypeStatsTable& stats, vector<NetStatsTypeEntry>& outListEntry )
            {
                outListEntry.clear();
                for ( int32 type = 0; type < NetMessageTypeStatsTable::kTypeCount; ++type )
                {
                    const NetMessageTypeStats& entry = stats.get( static_cast<uint8>( type ) );
                    if ( entry._messageCount == 0 )
                        continue;
                    outListEntry.push_back( NetStatsTypeEntry{ entry, static_cast<uint8>( type ) } );
                }
                VectorUtil::sort( outListEntry, Lexicographic<Descending<&NetStatsTypeEntry::_byteCount>, Ascending<&NetStatsTypeEntry::_type>>{} ); // 큰 것부터, 같으면 종류 번호 순
                if ( outListEntry.size() > static_cast<size_t>( NetStatsReport::kMaxTypeEntry ) )
                    outListEntry.resize( static_cast<size_t>( NetStatsReport::kMaxTypeEntry ) );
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
            {                        "connections",        &DebugReplyLine::appendNumberField<&NetStatsReport::_connectionCount>,        &DebugReplyLine::parseNumberField<&NetStatsReport::_connectionCount>},
            {                        "sentPackets",        &DebugReplyLine::appendNumberField<&NetStatsReport::_sentPacketCount>,        &DebugReplyLine::parseNumberField<&NetStatsReport::_sentPacketCount>},
            {                    "receivedPackets",    &DebugReplyLine::appendNumberField<&NetStatsReport::_receivedPacketCount>,    &DebugReplyLine::parseNumberField<&NetStatsReport::_receivedPacketCount>},
            {                             "resent",     &DebugReplyLine::appendNumberField<&NetStatsReport::_resentMessageCount>,     &DebugReplyLine::parseNumberField<&NetStatsReport::_resentMessageCount>},
            {                            "sentBps",     &DebugReplyLine::appendNumberField<&NetStatsReport::_sentBytesPerSecond>,     &DebugReplyLine::parseNumberField<&NetStatsReport::_sentBytesPerSecond>},
            {                        "receivedBps", &DebugReplyLine::appendNumberField<&NetStatsReport::_receivedBytesPerSecond>, &DebugReplyLine::parseNumberField<&NetStatsReport::_receivedBytesPerSecond>},
            {                              "rttMs",        &DebugReplyLine::appendNumberField<&NetStatsReport::_rttMilliseconds>,        &DebugReplyLine::parseNumberField<&NetStatsReport::_rttMilliseconds>},
            {                        "lossPercent",            &DebugReplyLine::appendNumberField<&NetStatsReport::_lossPercent>,            &DebugReplyLine::parseNumberField<&NetStatsReport::_lossPercent>},
            {                              "kinds",        &NetStatsReportInternal::appendTypes<&NetStatsReport::_listTypeEntry>,        &NetStatsReportInternal::parseTypes<&NetStatsReport::_listTypeEntry>},
            {                          "sentTypes",    &NetStatsReportInternal::appendTypes<&NetStatsReport::_listSentTypeEntry>,    &NetStatsReportInternal::parseTypes<&NetStatsReport::_listSentTypeEntry>},
            { NetStatsReportInternal::kReplicasKey,                                                                      nullptr,                                      &NetStatsReportInternal::parseReplicas},
            {NetStatsReportInternal::kTruncatedKey,                                                                      nullptr,     &DebugReplyLine::parseNumberField<&NetStatsReport::_truncatedLineBytes>},
        };
    } // namespace

    bool NetStatsReport::isValidReplicaName( string_view name )
    {
        return StringUtil::isTokenText( name, std::numeric_limits<int32>::max(), "_.-" ); // 이름 길이 상한은 없다(줄 길이가 막는다)
    }

    void NetStatsReport::populateTypes( const NetMessageTypeStatsTable& receivedStats, const NetMessageTypeStatsTable& sentStats )
    {
        NetStatsReportInternal::populateEntries( receivedStats, _listTypeEntry );
        NetStatsReportInternal::populateEntries( sentStats, _listSentTypeEntry );
    }

    string NetStatsReport::makeLine() const
    {
        string text{ kLinePrefix };
        DebugReplyLine::appendKeyValues( text, kArrStatsField, *this );
        // 종류 칸은 각 `kMaxTypeEntry` 개라 머리는 상한에 한참 못 미친다. 길이가 열린 칸은 복제 셈(이름 길이 제한 없음)뿐이라 거기서만 줄인다.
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
