#include "pch.h"

#include "Dev/Engine/World/Scene/StateHashHistoryReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Engine/World/Scene/StateHashHistorySubsystem.h"

namespace sw
{
    // 샘플 하나는 가장 길 때 `<20자리 틱>:<16자리 해시>,` = 38 바이트다.
    static_assert( 38u * StateHashHistoryReport::kMaxReportLineSamples + 32u <= DebugReplyLine::kMaxBytes, "kMaxReportLineSamples 가 한 줄 상한 안에 들어야 한다" );

    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHashHistoryField{};
        template <>
        constexpr PrivateField<&StateHashHistorySubsystem::_scene> kHashHistoryField<struct SceneRing>{};
        template <>
        constexpr PrivateField<&StateHashHistorySubsystem::_listChannel> kHashHistoryField<struct ChannelList>{};

        struct StateHashHistoryReportInternal
        {
            /** @brief 줄 @p name 의 링입니다. 없으면 nullptr 입니다. */
            static auto findRing( const StateHashHistorySubsystem& history, string_view name ) -> decltype( &kHashHistoryField<SceneRing>.read( history ) )
            {
                if ( name == StateHashHistorySubsystem::kSceneChannelName )
                    return &kHashHistoryField<SceneRing>.read( history );
                for ( const auto& channel : kHashHistoryField<ChannelList>.read( history ) )
                {
                    if ( channel._name == name )
                        return &channel._ring;
                }
                return nullptr;
            }
        };
    } // namespace

    void StateHashHistoryReport::collectChannelNames( const StateHashHistorySubsystem& history, vector<string>& outListName )
    {
        outListName.clear();
        for ( const auto& channel : kHashHistoryField<ChannelList>.read( history ) )
        {
            outListName.push_back( channel._name );
        }
    }

    bool StateHashHistoryReport::hasChannel( const StateHashHistorySubsystem& history, string_view name )
    {
        return StateHashHistoryReportInternal::findRing( history, name ) != nullptr;
    }

    bool StateHashHistoryReport::tryGetLatest( const StateHashHistorySubsystem& history, string_view name, StateHashSample& outSample )
    {
        const auto* const pRing = StateHashHistoryReportInternal::findRing( history, name );
        if ( pRing == nullptr || pRing->empty() )
            return false;
        outSample = pRing->back();
        return true;
    }

    void StateHashHistoryReport::collect( const StateHashHistorySubsystem& history, string_view name, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample )
    {
        outListSample.clear();
        const auto* const pRing = StateHashHistoryReportInternal::findRing( history, name );
        if ( pRing == nullptr )
            return;
        for ( const StateHashSample& sample : *pRing )
        {
            if ( outListSample.size() >= count )
                break;
            if ( sample._tick >= fromTick )
                outListSample.push_back( sample );
        }
    }

    void StateHashHistoryReport::writeReport( const vector<StateHashSample>& listSample, string& outText )
    {
        for ( const StateHashSample& sample : listSample )
        {
            StringUtil::appendNumber( outText, sample._tick );
            outText += ' ';
            HexUtil::appendUint64( outText, sample._hash );
            outText += '\n';
        }
    }

    bool StateHashHistoryReport::writeReportLine( const vector<StateHashSample>& listSample, string& outText )
    {
        outText = kReportLinePrefix;
        outText += ' ';
        if ( listSample.empty() )
        {
            outText += '-';
            return true;
        }
        string block;
        writeReport( listSample, block ); // `<tick> <hash>\n` 줄들 — 한 줄 판은 공백을 ':' 로, 줄 끝을 ',' 로 바꾼다
        for ( utf8& ch : block )
        {
            if ( ch == ' ' )
                ch = ':';
            else if ( ch == '\n' )
                ch = ',';
        }
        block.pop_back(); // 마지막 ','
        outText += block;
        if ( DebugReplyLine::canFit( outText.size() ) == false )
        {
            SW_LOG_ERROR_ID( "State.ReportLineTooLong", "StateHashHistoryReport: the hash line is %# bytes for %# samples, over the %# byte line limit - not written", outText.size(), listSample.size(),
                             DebugReplyLine::kMaxBytes );
            outText.clear();
            return false;
        }
        return true;
    }

    bool StateHashHistoryReport::tryParseReportLine( string_view line, vector<StateHashSample>& outListSample )
    {
        const size_t prefixAt = line.find( kReportLinePrefix );
        if ( prefixAt == string_view::npos )
            return false;
        outListSample.clear();
        string_view body = StringUtil::trim( line.substr( prefixAt + string_view( kReportLinePrefix ).size() ) );
        body             = body.substr( 0, body.find_first_of( " \t" ) ); // 로그 꼬리는 읽지 않는다
        if ( DebugReplyLine::canFit( static_cast<size_t>( body.data() + body.size() - ( line.data() + prefixAt ) ) ) == false )
            return false; // 쓰는 쪽이 만들 수 없는 길이 — 잘린 줄이거나 다른 글이다
        if ( body == "-" )
            return true;
        for ( const string_view item : StringUtil::split( body, "," ) )
        {
            const size_t    colon = item.find( ':' );
            StateHashSample sample;
            const bool      bHasTick = colon != string_view::npos && StringUtil::parseUint64( item.substr( 0, colon ), sample._tick );
            const bool      bHasHash = bHasTick && Hash::tryParseText( item.substr( colon + 1 ), sample._hash );
            if ( bHasHash == false )
            {
                outListSample.clear();
                return false;
            }
            outListSample.push_back( sample );
        }
        return true;
    }
} // namespace sw
