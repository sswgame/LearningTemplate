#include "pch.h"

#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    // 샘플 하나는 가장 길 때 `<20자리 틱>:<16자리 해시>,` = 38 바이트다.
    static_assert( 38u * StateHashHistorySubsystem::kMaxReportLineSamples + 32u <= DebugReplyLine::kMaxBytes, "kMaxReportLineSamples 가 한 줄 상한 안에 들어야 한다" );

    bool StateHashHistorySubsystem::tryGetLatestFrom( const Ring& ring, StateHashSample& outSample )
    {
        if ( ring.empty() )
            return false;
        outSample = ring.back();
        return true;
    }

    void StateHashHistorySubsystem::collectFrom( const Ring& ring, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample )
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

    void StateHashHistorySubsystem::recordActiveScene( uint64 tick )
    {
        if ( isRecording() == false || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        StateHashSample latest;
        if ( tryGetLatest( latest ) && latest._tick == tick )
            return;
        const Scene* pScene = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getActiveScene();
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
            if ( tryGetLatestFrom( channel._ring, channelLatest ) && channelLatest._tick == sample._tick )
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
        return tryGetLatestFrom( _scene, outSample );
    }

    void StateHashHistorySubsystem::collect( uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        collectFrom( _scene, fromTick, count, outListSample );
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
        return _subscriptionTarget.makeSubscription( pProvider );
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
        return pRing != nullptr && tryGetLatestFrom( *pRing, outSample );
    }

    void StateHashHistorySubsystem::collectChannel( string_view name, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample ) const
    {
        outListSample.clear();
        const Ring* const pRing = findRing( name );
        if ( pRing != nullptr )
            collectFrom( *pRing, fromTick, count, outListSample );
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

    // 게임 모듈에도 보인다 — 키트가 이름 붙은 해시 줄을 단다(`DestructionNetSessionComponent` 의 `destruction` 줄, 언리얼 게임 코드도 네트워크 예측 · 리플레이 디버그 해시를 직접 남긴다).
    SW_ENGINE_SUBSYSTEM( StateHashHistorySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
