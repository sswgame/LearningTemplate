#include "pch.h"

#include "Engine/World/Scene/GameObjectHash.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/DebugReplyLine.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct SceneStateHashInternal
        {
            static constexpr int32 kLastControlByte = 0x20; ///< 공백과 그 아래 바이트는 퍼센트로 적는다
            static constexpr int32 kDeleteByte      = 0x7F;
            static constexpr int32 kHashTextSize    = 16; ///< 64 비트 해시의 16진 글자 수

            /** @brief 오브젝트 하나의 해시입니다 — 이름 · 활성, 그리고 컴포넌트마다(소유 순서, 파생 컴포넌트 빼고) `Component::hashCombineState` 가 접은 상태. */
            static uint64 hashObject( const GameObject& object )
            {
                Hasher builder;
                builder.add( object.getName() );
                builder.add( static_cast<uint8>( object.isActiveSelf() ? 1 : 0 ) );
                object.forEachComponent( [&builder]( const Component* pComponent )
                {
                    if ( pComponent->isTransient() == false ) // 붙인 쪽이 다시 붙이는 파생 컴포넌트는 상태가 아니다
                        pComponent->hashCombineState( builder );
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

            /** @brief 이름에서 그대로 둘 글자입니다. 줄 구분 · 로그 꼬리 구분에 쓰는 글자와 제어 문자, '%' 자신은 `%XX` 로 쓴다(사람이 읽는 줄이라 그 밖은 남긴다). */
            static bool isKeptNameChar( utf8 ch )
            {
                return ( ch == '%' || ch == ',' || ch == ':' || static_cast<uint8>( ch ) <= kLastControlByte || static_cast<uint8>( ch ) == kDeleteByte ) == false;
            }
        };

        /** @brief 이력 줄(`StateHashHistorySubsystem::Ring` — 실행 중 용량 `RingBuffer`)을 읽는 도우미입니다. 줄 형식은 이력의 비공개 이름이라 템플릿으로 받는다. */
        struct StateHashHistoryInternal
        {
            /** @brief 가장 새 표본입니다. 비었으면 false 입니다. */
            template <typename TRing>
            [[nodiscard]] static bool tryGetLatest( const TRing& ring, StateHashSample& outSample )
            {
                if ( ring.empty() )
                    return false;
                outSample = ring.back();
                return true;
            }

            /** @brief 틱 @p fromTick 이상인 표본을 오래된 것부터 @p count 개까지 모읍니다. */
            template <typename TRing>
            static void collect( const TRing& ring, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample )
            {
                outListSample.clear();
                for ( const StateHashSample& sample : ring )
                {
                    if ( outListSample.size() >= count )
                        break;
                    if ( sample._tick >= fromTick )
                        outListSample.push_back( sample );
                }
            }
        };
    } // namespace

    // 샘플 하나는 가장 길 때 `<20자리 틱>:<16자리 해시>,` = 38 바이트다.
    static_assert( 38u * StateHashHistorySubsystem::kMaxReportLineSamples + 32u <= DebugReplyLine::kMaxBytes, "kMaxReportLineSamples 가 한 줄 상한 안에 들어야 한다" );

    uint64 GameObjectHash::compute( const SceneIterationKey& key, const GameObjectManager& manager )
    {
        // 오브젝트 해시를 (이름, 해시) 정수 순으로 접는다 — 실수 비교로 정렬하면 NaN 에서 순서가 깨진다(std::sort 미정의 동작).
        vector<GameObjectHash> listObject;
        collectObjects( key, manager, listObject );
        return fold( listObject );
    }

    uint64 GameObjectHash::fold( const vector<GameObjectHash>& listObject )
    {
        Hasher builder;
        for ( const GameObjectHash& object : listObject )
        {
            builder.add( object._name, TextCase::IgnoreCase ); // `addName` 과 같은 값 — 오브젝트 이름은 글로 들었다
            builder.add( object._hash );
        }
        return builder.finish();
    }

    void GameObjectHash::collectObjects( const SceneIterationKey& key, const GameObjectManager& manager, vector<GameObjectHash>& outListObject )
    {
        // 비용은 이름 있는 오브젝트 × 컴포넌트 수의 가상 호출이다 — 이력이 켜진 틱에만 돈다. 측정은 이 구간과 오브젝트 수 카운터로 본다.
        SW_PROFILE_SCOPE( "GT.StateHash.collect" );
        // 리플레이 기록은 틱마다 같은 목록으로 부른다. 비우고 새로 넣으면 짧은 문자열 칸을 넘는 이름마다 틱마다 힙에 다시 잡으므로, 있는 칸의 문자열 버퍼에 덮어쓴다.
        size_t objectCount = 0;
        manager.forEachGameObject( key, [&outListObject, &objectCount]( const GameObject* pObject )
        {
            if ( pObject->getName().empty() || pObject->isTransient() ) // 세운 쪽이 상태에서 다시 세우는 파생 오브젝트는 상태가 아니다
                return;
            GameObjectHash& object = objectCount < outListObject.size() ? outListObject[objectCount] : outListObject.emplace_back();
            ++objectCount;
            object._name = pObject->getName().c_str();
            object._hash = SceneStateHashInternal::hashObject( *pObject );
        } );
        outListObject.resize( objectCount );
        SW_PROFILE_COUNT( "GT.StateHash.objects", static_cast<uint32>( outListObject.size() ) );
        VectorUtil::sort( outListObject, []( const GameObjectHash& left, const GameObjectHash& right )
        {
            return left._name != right._name ? left._name < right._name : left._hash < right._hash;
        } );
    }

    void GameObjectHash::writeObjectReport( const vector<GameObjectHash>& listObject, string& outText )
    {
        for ( const GameObjectHash& object : listObject )
        {
            HexUtil::appendUint64( outText, object._hash );
            outText += ' ';
            outText += object._name;
            outText += '\n';
        }
    }

    bool GameObjectHash::parseObjectReport( string_view text, vector<GameObjectHash>& outListObject )
    {
        outListObject.clear();
        bool bValid = true;
        StringUtil::forEachLine( text, [&outListObject, &bValid]( const string_view line )
        {
            if ( line.empty() )
                return true;
            GameObjectHash object;
            bValid = line.size() > SceneStateHashInternal::kHashTextSize + 1 && line[SceneStateHashInternal::kHashTextSize] == ' ' && Hash::tryParseText( line.substr( 0, SceneStateHashInternal::kHashTextSize ), object._hash );
            if ( bValid )
            {
                object._name = string( line.substr( SceneStateHashInternal::kHashTextSize + 1 ) );
                outListObject.push_back( std::move( object ) );
            }
            return bValid;
        } );
        if ( bValid == false )
            outListObject.clear();
        return bValid;
    }

    void GameObjectHash::writeTickedObjectReport( uint64 tick, const vector<GameObjectHash>& listObject, string& outText )
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "tick %#\n", tick );
        outText = textBuilder.toString();
        writeObjectReport( listObject, outText );
    }

    bool GameObjectHash::parseTickedObjectReport( string_view text, uint64& outTick, vector<GameObjectHash>& outListObject )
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

    bool GameObjectHash::writeObjectReportLine( uint64 tick, const vector<GameObjectHash>& listObject, string& outLine )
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

    bool GameObjectHash::tryParseObjectReportLine( string_view line, uint64& outTick, vector<GameObjectHash>& outListObject )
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
                const bool     bHasHash = colon == SceneStateHashInternal::kHashTextSize && Hash::tryParseText( item.substr( 0, colon ), object._hash );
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

    bool GameObjectHash::findDifferingObjects( const vector<GameObjectHash>& listLeft, const vector<GameObjectHash>& listRight, vector<string>& outListName )
    {
        outListName.clear();
        const auto less = []( const GameObjectHash& first, const GameObjectHash& second )
        {
            return first._name != second._name ? first._name < second._name : first._hash < second._hash;
        };
        vector<GameObjectHash> listSortedLeft  = listLeft;
        vector<GameObjectHash> listSortedRight = listRight;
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
        VectorUtil::sortUnique( outListName ); // 병합 순서라 이미 오름차순이다
        return outListName.empty() == false;
    }

    void GameObjectHash::appendDigest( const vector<GameObjectHash>& listObject, vector<uint8>& outBytes )
    {
        for ( const GameObjectHash& object : listObject )
        {
            ByteOrderCodec::appendUint32( outBytes, SceneStateHashInternal::hashDigestName( object._name ) );
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( object._hash ) );
        }
    }

    bool GameObjectHash::findDifferingFromDigest( const vector<uint8>& digest, const vector<GameObjectHash>& listObject, vector<string>& outListName )
    {
        outListName.clear();
        if ( digest.size() % kDigestEntryBytes != 0 )
            return false;
        // 두 쪽을 (이름, 해시 아래 32 비트) 목록으로 맞춘 뒤 `findDifferingObjects` 로 견준다. 기록 쪽 이름은 재생 쪽에서 이름 해시가 같은 오브젝트의 이름이다.
        vector<GameObjectHash>        listReplayed;
        unordered_map<uint32, size_t> mapNameHashToIndex; // 이름 해시가 겹치면 먼저 나온 것을 쓴다(`emplace` 가 뒤의 것을 버린다)
        listReplayed.reserve( listObject.size() );
        mapNameHashToIndex.reserve( listObject.size() );
        for ( const GameObjectHash& object : listObject )
        {
            GameObjectHash& replayed = listReplayed.emplace_back();
            replayed._name           = object._name;
            replayed._hash           = static_cast<uint32>( object._hash );
            mapNameHashToIndex.emplace( SceneStateHashInternal::hashDigestName( object._name ), listReplayed.size() - 1 );
        }
        vector<GameObjectHash> listRecorded;
        listRecorded.reserve( digest.size() / kDigestEntryBytes );
        ByteReader reader( digest.data(), digest.size() );
        while ( reader.getRemainingByteCount() > 0 )
        {
            const uint32    nameHash = reader.readUint32();
            GameObjectHash& recorded = listRecorded.emplace_back();
            recorded._hash           = reader.readUint32();
            const auto found         = mapNameHashToIndex.find( nameHash );
            if ( found != mapNameHashToIndex.end() )
            {
                recorded._name = listReplayed[found->second]._name;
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
        GameObjectHash::collectObjects( SceneIterationKey{}, *pScene->getObjectManager(), _listGameObject );
        record( tick, GameObjectHash::fold( _listGameObject ) );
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
            if ( channel._pProvider == nullptr || channel._pProvider->trySampleStateHash( hostTick, sample ) == false )
                continue;
            StateHashSample channelLatest;
            if ( StateHashHistoryInternal::tryGetLatest( channel._ring, channelLatest ) && channelLatest._tick == sample._tick )
                continue;
            channel._ring.push( sample );
        }
    }

    void StateHashHistorySubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            setCapacity( _capacity ); // 줄을 비운다 — 기록은 게임이 끝난 뒤에 읽는다
    }

    const utf8* StateHashHistorySubsystem::findGameInstanceStateName() const
    {
        StateHashSample latest{};
        return tryGetLatest( latest ) ? "state hash samples" : nullptr;
    }

    void StateHashHistorySubsystem::setCapacity( uint32 capacity )
    {
        _capacity = capacity;
        _scene.initialize( capacity );
        for ( Channel& channel : _listChannel )
        {
            channel._ring.initialize( capacity );
        }
    }

    void StateHashHistorySubsystem::record( uint64 tick, uint64 hash )
    {
        _scene.push( StateHashSample{ tick, hash } );
    }

    bool StateHashHistorySubsystem::tryGetLatest( StateHashSample& outSample ) const
    {
        return StateHashHistoryInternal::tryGetLatest( _scene, outSample );
    }

    void StateHashHistorySubsystem::collect( uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        StateHashHistoryInternal::collect( _scene, fromTick, count, outListSample );
    }

    bool StateHashHistorySubsystem::isValidChannelName( string_view name )
    {
        constexpr size_t kMaxNameLength = 32;
        const bool       bLengthValid   = name.empty() == false && name.size() <= kMaxNameLength;
        if ( bLengthValid == false || name == kSceneChannelName )
            return false;
        for ( const utf8 ch : name )
        {
            const bool bAllowed = CharUtil::isLower( ch ) || CharUtil::isDigit( ch ) || CharUtil::isAnyOf( ch, "_.-" );
            if ( bAllowed == false )
                return false;
        }
        return true;
    }

    const StateHashHistorySubsystem::Ring* StateHashHistorySubsystem::findRing( string_view name ) const
    {
        if ( name == kSceneChannelName )
            return &_scene;
        const Channel* const pChannel = VectorUtil::findBy<&Channel::_name>( _listChannel, name );
        return pChannel != nullptr ? &pChannel->_ring : nullptr;
    }

    Subscription StateHashHistorySubsystem::registerChannel( string_view name, const IStateHashProvider* pProvider )
    {
        if ( pProvider == nullptr || isValidChannelName( name ) == false )
        {
            SW_LOG_ERROR_ID( "State.ChannelInvalid", "StateHashHistorySubsystem: channel '%#' not registered - the name must be [a-z0-9_.-] (1-32, not 'scene') and the provider must exist", name );
            return Subscription{};
        }
        Channel* pChannel = VectorUtil::findBy<&Channel::_name>( _listChannel, name );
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
            added._ring.initialize( _capacity );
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
        return findRing( name ) != nullptr;
    }

    bool StateHashHistorySubsystem::tryGetLatestChannel( string_view name, StateHashSample& outSample ) const
    {
        const Ring* const pRing = findRing( name );
        return pRing != nullptr && StateHashHistoryInternal::tryGetLatest( *pRing, outSample );
    }

    void StateHashHistorySubsystem::collectChannel( string_view name, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        outListSample.clear();
        const Ring* const pRing = findRing( name );
        if ( pRing != nullptr )
            StateHashHistoryInternal::collect( *pRing, fromTick, count, outListSample );
    }

    void StateHashHistorySubsystem::writeReport( const vector<StateHashSample>& listSample, string& outText )
    {
        for ( const StateHashSample& sample : listSample )
        {
            StringUtil::appendNumber( outText, sample._tick );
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

    bool StateHashHistorySubsystem::parseReport( string_view text, vector<StateHashSample>& outListSample )
    {
        outListSample.clear();
        for ( const string_view line : StringUtil::split( text, "\n", StringUtil::kSplitTrimDropEmpty ) )
        {
            const size_t    space = line.find( ' ' );
            StateHashSample sample;
            const bool      bHasTick = space != string_view::npos && StringUtil::parseUint64( line.substr( 0, space ), sample._tick );
            const bool      bHasHash = bHasTick && Hash::tryParseText( line.substr( space + 1 ), sample._hash );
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

    // 게임 모듈에도 보인다 — 키트가 이름 붙은 해시 줄을 단다(`DestructionNetSessionComponent` 의 `destruction` 줄, 언리얼 게임 코드도 네트워크 예측 · 리플레이 디버그 해시를 직접 남긴다).
    SW_ENGINE_SUBSYSTEM_SLOT( StateHashHistorySubsystem );
    SW_ENGINE_SUBSYSTEM( StateHashHistorySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
