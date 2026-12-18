#include "pch.h"

#include "Engine/Scene/SceneObjectHash.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/DebugReplyLine.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>
#include <charconv>
#include <cstring>

namespace sw
{
    namespace
    {
        struct SceneStateHashInternal
        {
            /** @brief 오브젝트 하나의 해시입니다 — 이름 · 활성, 그리고 컴포넌트마다(소유 순서, 파생 컴포넌트 빼고) `Component::foldStateHash` 가 접은 상태. */
            static uint64 hashObject( const GameObject& object )
            {
                Hasher builder;
                builder.add( object.getName() );
                builder.add( static_cast<uint8>( object.isActiveSelf() ? 1 : 0 ) );
                object.forEachComponent( [&builder]( const Component* pComponent )
                {
                    if ( pComponent->isTransient() == false ) // 붙인 쪽이 다시 붙이는 파생 컴포넌트는 상태가 아니다
                        pComponent->foldStateHash( builder );
                } );
                return builder.finish();
            }

            /** @brief 요약(`appendDigest`)에 싣는 이름 해시입니다. `compute` 가 접는 이름과 같게 대소문자를 무시한다. */
            static uint32 hashDigestName( const string& name )
            {
                Hasher builder;
                builder.add( name, TextCase::IgnoreCase );
                return static_cast<uint32>( builder.finish() );
            }

            struct Entry
            {
                string _name;
                uint8  _bActive{ 0 };
                float3 _position{};
            };

            /** @brief 이름에서 그대로 둘 글자입니다. 줄 구분 · 로그 꼬리 구분에 쓰는 글자와 제어 문자, '%' 자신은 `%XX` 로 쓴다(사람이 읽는 줄이라 그 밖은 남긴다). */
            static bool isKeptNameChar( utf8 ch )
            {
                return ( ch == '%' || ch == ',' || ch == ':' || static_cast<uint8>( ch ) <= 0x20 || static_cast<uint8>( ch ) == 0x7F ) == false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    // 샘플 하나는 가장 길 때 `<20자리 틱>:<16자리 해시>,` = 38 바이트다.
    static_assert( 38u * StateHashHistorySubsystem::kMaxReportLineSamples + 32u <= DebugReplyLine::kMaxBytes, "kMaxReportLineSamples 가 한 줄 상한 안에 들어야 한다" );

    uint64 SceneObjectHash::compute( const SceneIterationKey& key, const GameObjectManager& manager )
    {
        // 오브젝트 해시를 (이름, 해시) 정수 순으로 접는다 — 실수 비교로 정렬하면 NaN 에서 순서가 깨진다(std::sort 미정의 동작).
        vector<SceneObjectHash> listObject;
        collectObjects( key, manager, listObject );
        return fold( listObject );
    }

    uint64 SceneObjectHash::fold( const vector<SceneObjectHash>& listObject )
    {
        Hasher builder;
        for ( const SceneObjectHash& object : listObject )
        {
            builder.add( object._name, TextCase::IgnoreCase ); // `addName` 과 같은 값 — 오브젝트 이름은 글로 들었다
            builder.add( object._hash );
        }
        return builder.finish();
    }

    void SceneObjectHash::collectObjects( const SceneIterationKey& key, const GameObjectManager& manager, vector<SceneObjectHash>& outListObject )
    {
        // 비용은 이름 있는 오브젝트 × 컴포넌트 수의 가상 호출이다 — 이력이 켜진 틱에만 돈다. 측정은 이 구간과 오브젝트 수 카운터로 본다.
        SW_PROFILE_SCOPE( "GT.StateHash.collect" );
        // 리플레이 기록은 틱마다 같은 목록으로 부른다. 비우고 새로 넣으면 짧은 문자열 칸을 넘는 이름마다 틱마다 힙에 다시 잡으므로, 있는 칸의 문자열 버퍼에 덮어쓴다.
        size_t objectCount = 0;
        manager.forEachGameObject( key, [&outListObject, &objectCount]( const GameObject* pObject )
        {
            if ( pObject->getName().empty() || pObject->isTransient() ) // 세운 쪽이 상태에서 다시 세우는 파생 오브젝트는 상태가 아니다
                return;
            SceneObjectHash& object = objectCount < outListObject.size() ? outListObject[objectCount] : outListObject.emplace_back();
            ++objectCount;
            object._name = pObject->getName().c_str();
            object._hash = SceneStateHashInternal::hashObject( *pObject );
        } );
        outListObject.resize( objectCount );
        SW_PROFILE_COUNT( "GT.StateHash.objects", static_cast<uint32>( outListObject.size() ) );
        VectorUtil::sort( outListObject, []( const SceneObjectHash& left, const SceneObjectHash& right )
        {
            return left._name != right._name ? left._name < right._name : left._hash < right._hash;
        } );
    }

    void SceneObjectHash::writeObjectReport( const vector<SceneObjectHash>& listObject, string& outText )
    {
        for ( const SceneObjectHash& object : listObject )
        {
            HexUtil::appendUint64( outText, object._hash );
            outText += ' ';
            outText += object._name;
            outText += '\n';
        }
    }

    bool SceneObjectHash::parseObjectReport( string_view text, vector<SceneObjectHash>& outListObject )
    {
        outListObject.clear();
        for ( string_view line : StringUtil::split( text, "\n" ) )
        {
            while ( line.empty() == false && ( line.back() == '\r' ) )
            {
                line.remove_suffix( 1 );
            }
            if ( line.empty() )
                continue;
            SceneObjectHash object;
            const bool      bHasHash = line.size() > 17 && line[16] == ' ' && StringUtil::parseUint64( line.substr( 0, 16 ), object._hash, 16 );
            if ( bHasHash == false )
            {
                outListObject.clear();
                return false;
            }
            object._name = string( line.substr( 17 ) );
            outListObject.push_back( object );
        }
        return true;
    }

    void SceneObjectHash::writeTickedObjectReport( uint64 tick, const vector<SceneObjectHash>& listObject, string& outText )
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "tick %#\n", tick );
        outText = string( textBuilder.view() );
        writeObjectReport( listObject, outText );
    }

    bool SceneObjectHash::parseTickedObjectReport( string_view text, uint64& outTick, vector<SceneObjectHash>& outListObject )
    {
        outListObject.clear();
        constexpr string_view kPrefix = "tick ";
        const size_t          lineEnd = text.find( '\n' );
        if ( text.substr( 0, kPrefix.size() ) != kPrefix || lineEnd == string_view::npos )
            return false;
        string_view tickText = text.substr( kPrefix.size(), lineEnd - kPrefix.size() );
        while ( tickText.empty() == false && tickText.back() == '\r' )
        {
            tickText.remove_suffix( 1 );
        }
        uint64 tick = 0;
        if ( StringUtil::parseUint64( tickText, tick ) == false )
            return false;
        if ( parseObjectReport( text.substr( lineEnd + 1 ), outListObject ) == false )
            return false;
        outTick = tick;
        return true;
    }

    bool SceneObjectHash::writeObjectReportLine( uint64 tick, const vector<SceneObjectHash>& listObject, string& outLine )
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
            PercentUtil::appendEncoded( outLine, listObject[index]._name, &SceneStateHashInternal::isKeptNameChar );
        }
        if ( DebugReplyLine::canFit( outLine.size() ) == false )
        {
            SW_LOG_ERROR_ID( "State.ReportLineTooLong", "SceneStateHash: the object report line is %# bytes for %# objects, over the %# byte line limit - not written", outLine.size(), listObject.size(), DebugReplyLine::kMaxBytes );
            outLine.clear();
            return false;
        }
        return true;
    }

    bool SceneObjectHash::tryParseObjectReportLine( string_view line, uint64& outTick, vector<SceneObjectHash>& outListObject )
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
                const size_t    colon = item.find( ':' );
                SceneObjectHash object;
                const bool      bHasHash = colon == 16 && StringUtil::parseUint64( item.substr( 0, colon ), object._hash, 16 );
                const bool      bHasName = bHasHash && colon + 1 < item.size() && PercentUtil::decode( item.substr( colon + 1 ), object._name );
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

    bool SceneObjectHash::findDifferingObjects( const vector<SceneObjectHash>& listLeft, const vector<SceneObjectHash>& listRight, vector<string>& outListName )
    {
        outListName.clear();
        const auto less = []( const SceneObjectHash& first, const SceneObjectHash& second )
        {
            return first._name != second._name ? first._name < second._name : first._hash < second._hash;
        };
        vector<SceneObjectHash> listSortedLeft  = listLeft;
        vector<SceneObjectHash> listSortedRight = listRight;
        VectorUtil::sort( listSortedLeft, less );
        VectorUtil::sort( listSortedRight, less );
        size_t leftIndex  = 0;
        size_t rightIndex = 0;
        while ( leftIndex < listSortedLeft.size() || rightIndex < listSortedRight.size() )
        {
            const bool bLeftOnly  = rightIndex >= listSortedRight.size() || ( leftIndex < listSortedLeft.size() && less( listSortedLeft[leftIndex], listSortedRight[rightIndex] ) );
            const bool bRightOnly = leftIndex >= listSortedLeft.size() || ( rightIndex < listSortedRight.size() && less( listSortedRight[rightIndex], listSortedLeft[leftIndex] ) );
            if ( bLeftOnly )
            {
                outListName.push_back( listSortedLeft[leftIndex++]._name );
            }
            else if ( bRightOnly )
            {
                outListName.push_back( listSortedRight[rightIndex++]._name );
            }
            else
            {
                ++leftIndex;
                ++rightIndex;
            }
        }
        outListName.erase( std::unique( outListName.begin(), outListName.end() ), outListName.end() );
        return outListName.empty() == false;
    }

    void SceneObjectHash::appendDigest( const vector<SceneObjectHash>& listObject, vector<uint8>& outBytes )
    {
        outBytes.reserve( outBytes.size() + listObject.size() * kDigestEntryBytes );
        for ( const SceneObjectHash& object : listObject )
        {
            ByteOrderCodec::appendUint32( outBytes, SceneStateHashInternal::hashDigestName( object._name ) );
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( object._hash ) );
        }
    }

    bool SceneObjectHash::findDifferingFromDigest( const vector<uint8>& digest, const vector<SceneObjectHash>& listObject, vector<string>& outListName )
    {
        outListName.clear();
        if ( digest.size() % kDigestEntryBytes != 0 )
            return false;
        // 두 쪽을 (이름, 해시 아래 32 비트) 목록으로 맞춘 뒤 `findDifferingObjects` 로 견준다. 기록 쪽 이름은 재생 쪽에서 이름 해시가 같은 오브젝트의 이름이다.
        vector<SceneObjectHash> listReplayed;
        vector<uint32>          listReplayedNameHash;
        listReplayed.reserve( listObject.size() );
        listReplayedNameHash.reserve( listObject.size() );
        for ( const SceneObjectHash& object : listObject )
        {
            SceneObjectHash& replayed = listReplayed.emplace_back();
            replayed._name            = object._name;
            replayed._hash            = static_cast<uint32>( object._hash );
            listReplayedNameHash.push_back( SceneStateHashInternal::hashDigestName( object._name ) );
        }
        vector<SceneObjectHash> listRecorded;
        listRecorded.reserve( digest.size() / kDigestEntryBytes );
        ByteReader reader( digest.data(), digest.size() );
        while ( reader.getRemainingByteCount() > 0 )
        {
            const uint32     nameHash = reader.readUint32();
            SceneObjectHash& recorded = listRecorded.emplace_back();
            recorded._hash            = reader.readUint32();
            const auto found          = std::find( listReplayedNameHash.begin(), listReplayedNameHash.end(), nameHash );
            if ( found != listReplayedNameHash.end() )
            {
                recorded._name = listReplayed[static_cast<size_t>( found - listReplayedNameHash.begin() )]._name;
            }
            else
            {
                recorded._name = "#";
                HexUtil::appendUint64( recorded._name, nameHash, 8 );
            }
        }
        // 반환 값은 요약을 읽었는지다. 다른 것이 있는지는 부르는 쪽이 @p outListName 으로 본다.
        (void)findDifferingObjects( listRecorded, listReplayed, outListName );
        return true;
    }

    void StateHashHistorySubsystem::recordActiveScene( uint64 tick )
    {
        if ( isRecording() == false || engine::isEveryEngineSubsystemBound() == false )
            return;
        StateHashSample latest;
        if ( tryGetLatest( latest ) && latest._tick == tick )
            return;
        const Scene* pScene = engine::getSubsystem<SceneSubsystem>().getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        SceneObjectHash::collectObjects( SceneIterationKey{}, *pScene->getObjectManager(), _listSceneObject );
        record( tick, SceneObjectHash::fold( _listSceneObject ) );
        recordChannels( tick );
    }

    void StateHashHistorySubsystem::recordChannels( uint64 hostTick )
    {
        if ( isRecording() == false )
            return;
        // 키트의 줄은 같은 호스트 틱에 남긴다. 제공자가 바꾼 틱이 그 줄의 가장 최근 틱과 같으면 두 번 남기지 않는다(비교가 같은 틱의 두 값을 보지 않게).
        for ( Channel& channel : _listChannel )
        {
            StateHashSample sample;
            if ( channel._pProvider == nullptr || channel._pProvider->sampleStateHash( hostTick, sample ) == false )
                continue;
            StateHashSample channelLatest;
            if ( channel._ring.tryGetLatest( _capacity, channelLatest ) && channelLatest._tick == sample._tick )
                continue;
            channel._ring.record( _capacity, sample );
        }
    }

    void StateHashHistorySubsystem::Ring::reset( uint32 capacity )
    {
        _listSample.clear();
        _head = 0;
        if ( capacity > 0 )
            _listSample.reserve( capacity );
    }

    void StateHashHistorySubsystem::Ring::record( uint32 capacity, const StateHashSample& sample )
    {
        if ( capacity == 0 )
            return;
        if ( _listSample.size() < capacity )
        {
            _listSample.push_back( sample );
            return;
        }
        _listSample[_head] = sample;
        _head              = ( _head + 1 ) % capacity;
    }

    bool StateHashHistorySubsystem::Ring::tryGetLatest( uint32 capacity, StateHashSample& outSample ) const
    {
        if ( _listSample.empty() )
            return false;
        const size_t latest = _listSample.size() < capacity ? _listSample.size() - 1 : ( _head + capacity - 1 ) % capacity;
        outSample           = _listSample[latest];
        return true;
    }

    void StateHashHistorySubsystem::Ring::collect( uint32 capacity, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        outListSample.clear();
        const size_t size  = _listSample.size();
        const size_t start = size < capacity ? 0 : _head;
        for ( size_t offset = 0; offset < size && outListSample.size() < count; ++offset )
        {
            const StateHashSample& sample = _listSample[( start + offset ) % size];
            if ( sample._tick >= fromTick )
                outListSample.push_back( sample );
        }
    }

    void StateHashHistorySubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            setCapacity( _capacity ); // 줄을 비운다 — 기록은 게임이 끝난 뒤에 읽는다
    }

    const utf8* StateHashHistorySubsystem::findGameInstanceState() const
    {
        StateHashSample latest{};
        return tryGetLatest( latest ) ? "state hash samples" : nullptr;
    }

    void StateHashHistorySubsystem::setCapacity( uint32 capacity )
    {
        _capacity = capacity;
        _scene.reset( capacity );
        for ( Channel& channel : _listChannel )
        {
            channel._ring.reset( capacity );
        }
    }

    void StateHashHistorySubsystem::record( uint64 tick, uint64 hash )
    {
        _scene.record( _capacity, StateHashSample{ tick, hash } );
    }

    bool StateHashHistorySubsystem::tryGetLatest( StateHashSample& outSample ) const
    {
        return _scene.tryGetLatest( _capacity, outSample );
    }

    void StateHashHistorySubsystem::collect( uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        _scene.collect( _capacity, fromTick, count, outListSample );
    }

    bool StateHashHistorySubsystem::isValidChannelName( string_view name )
    {
        constexpr size_t kMaxNameLength = 32;
        const bool       bLengthValid   = name.empty() == false && name.size() <= kMaxNameLength;
        if ( bLengthValid == false || name == kSceneChannelName )
            return false;
        for ( const utf8 ch : name )
        {
            const bool bAllowed = ( 'a' <= ch && ch <= 'z' ) || ( '0' <= ch && ch <= '9' ) || ch == '_' || ch == '.' || ch == '-';
            if ( bAllowed == false )
                return false;
        }
        return true;
    }

    const StateHashHistorySubsystem::Channel* StateHashHistorySubsystem::findChannel( string_view name ) const
    {
        for ( const Channel& channel : _listChannel )
        {
            if ( channel._name == name )
                return &channel;
        }
        return nullptr;
    }

    Subscription StateHashHistorySubsystem::registerChannel( string_view name, const IStateHashProvider* pProvider )
    {
        if ( pProvider == nullptr || isValidChannelName( name ) == false )
        {
            SW_LOG_ERROR_ID( "State.ChannelInvalid", "StateHashHistorySubsystem: channel '%#' not registered - the name must be [a-z0-9_.-] (1-32, not 'scene') and the provider must exist", name );
            return Subscription{};
        }
        Channel* pChannel = nullptr;
        for ( Channel& channel : _listChannel )
        {
            pChannel = channel._name == name ? &channel : pChannel;
        }
        if ( pChannel != nullptr && pChannel->_pProvider != nullptr )
        {
            SW_LOG_ERROR_ID( "State.ChannelTaken", "StateHashHistorySubsystem: channel '%#' is already provided by another owner - not registered", name );
            return Subscription{};
        }
        if ( pChannel == nullptr )
        {
            if ( _listChannel.size() >= kMaxChannels )
            {
                SW_LOG_ERROR_ID( "State.ChannelLimit", "StateHashHistorySubsystem: more than %# channels - '%#' not registered", static_cast<int32>( kMaxChannels ), name );
                return Subscription{};
            }
            Channel& added = _listChannel.emplace_back();
            added._name    = string( name );
            added._ring.reset( _capacity );
            pChannel = &added;
        }
        pChannel->_pProvider = pProvider;
        return _subscriptions.issue( pProvider );
    }

    void StateHashHistorySubsystem::releaseProvider( const IStateHashProvider* pProvider )
    {
        for ( Channel& channel : _listChannel )
        {
            channel._pProvider = channel._pProvider == pProvider ? nullptr : channel._pProvider; // 이력은 남긴다
        }
    }

    void StateHashHistorySubsystem::collectChannelNames( vector<string>& outListName ) const
    {
        outListName.clear();
        for ( const Channel& channel : _listChannel )
        {
            outListName.push_back( channel._name );
        }
    }

    bool StateHashHistorySubsystem::hasChannel( string_view name ) const
    {
        return name == kSceneChannelName || findChannel( name ) != nullptr;
    }

    bool StateHashHistorySubsystem::tryGetLatestChannel( string_view name, StateHashSample& outSample ) const
    {
        if ( name == kSceneChannelName )
            return tryGetLatest( outSample );
        const Channel* pChannel = findChannel( name );
        return pChannel != nullptr && pChannel->_ring.tryGetLatest( _capacity, outSample );
    }

    void StateHashHistorySubsystem::collectChannel( string_view name, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        outListSample.clear();
        if ( name == kSceneChannelName )
        {
            collect( fromTick, count, outListSample );
            return;
        }
        const Channel* pChannel = findChannel( name );
        if ( pChannel != nullptr )
            pChannel->_ring.collect( _capacity, fromTick, count, outListSample );
    }

    void StateHashHistorySubsystem::writeReport( const vector<StateHashSample>& listSample, string& outText )
    {
        for ( const StateHashSample& sample : listSample )
        {
            utf8                       arrBuffer[constant::buffer::kMax32];
            const std::to_chars_result result = std::to_chars( arrBuffer, arrBuffer + sizeof( arrBuffer ), sample._tick );
            outText.append( arrBuffer, result.ptr );
            outText += ' ';
            HexUtil::appendUint64( outText, sample._hash );
            outText += '\n';
        }
    }

    bool StateHashHistorySubsystem::writeReportLine( const vector<StateHashSample>& listSample, string& outText )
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
            SW_LOG_ERROR_ID( "State.ReportLineTooLong", "StateHashHistorySubsystem: the hash line is %# bytes for %# samples, over the %# byte line limit - not written", outText.size(), listSample.size(),
                             DebugReplyLine::kMaxBytes );
            outText.clear();
            return false;
        }
        return true;
    }

    bool StateHashHistorySubsystem::tryParseReportLine( string_view line, vector<StateHashSample>& outListSample )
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
            const bool      bHasHash = bHasTick && StringUtil::parseUint64( item.substr( colon + 1 ), sample._hash, 16 );
            if ( bHasHash == false )
            {
                outListSample.clear();
                return false;
            }
            outListSample.push_back( sample );
        }
        return true;
    }

    bool StateHashHistorySubsystem::parseReport( string_view text, vector<StateHashSample>& outListSample )
    {
        outListSample.clear();
        for ( const string_view line : StringUtil::split( text, "\n", { ._bTrim = true, ._bDropEmpty = true } ) )
        {
            const size_t    space = line.find( ' ' );
            StateHashSample sample;
            const bool      bHasTick = space != string_view::npos && StringUtil::parseUint64( line.substr( 0, space ), sample._tick );
            const bool      bHasHash = bHasTick && StringUtil::parseUint64( line.substr( space + 1 ), sample._hash, 16 );
            // 읽지 못한 줄을 건너뛰면 그 틱이 비교에서 조용히 빠진다 — 다른 글(오류 답 · 다른 파일)을 이력으로 받지 않는다.
            if ( bHasHash == false )
            {
                outListSample.clear();
                return false;
            }
            outListSample.push_back( sample );
        }
        return true;
    }

    bool StateHashHistorySubsystem::findFirstDivergence( const vector<StateHashSample>& listLeft, const vector<StateHashSample>& listRight, uint64& outTick )
    {
        bool bFound = false;
        for ( const StateHashSample& left : listLeft )
        {
            for ( const StateHashSample& right : listRight )
            {
                const bool bDiffers = left._tick == right._tick && left._hash != right._hash;
                const bool bEarlier = bFound == false || left._tick < outTick;
                if ( bDiffers && bEarlier )
                {
                    outTick = left._tick;
                    bFound  = true;
                }
            }
        }
        return bFound;
    }
} // namespace sw

namespace sw
{
    // 게임 모듈에도 보인다 — 키트가 이름 붙은 해시 줄을 단다(`DestructionNetSessionComponent` 의 `destruction` 줄, 언리얼 게임 코드도 네트워크 예측 · 리플레이 디버그 해시를 직접 남긴다).
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( StateHashHistorySubsystem, GameVisible, GameInstance, Shared, (), SW_ENGINE_DEFAULT_FACTORY( StateHashHistorySubsystem ) );
} // namespace sw
