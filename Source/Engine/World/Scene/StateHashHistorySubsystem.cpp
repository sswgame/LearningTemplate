#include "pch.h"

#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    bool StateHashHistorySubsystem::tryGetLatestFrom( const Ring& ring, StateHashSample& outSample )
    {
        if ( ring.empty() )
            return false;
        outSample = ring.back();
        return true;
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

    // 게임 모듈에도 보인다 — 키트가 이름 붙은 해시 줄을 단다(`DestructionNetSessionComponent` 의 `destruction` 줄, 언리얼 게임 코드도 네트워크 예측 · 리플레이 디버그 해시를 직접 남긴다).
    SW_ENGINE_SUBSYSTEM( StateHashHistorySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
