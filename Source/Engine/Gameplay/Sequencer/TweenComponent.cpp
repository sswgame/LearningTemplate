#include "pch.h"

#include "Engine/Gameplay/Sequencer/TweenComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    TweenComponent::TweenComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TweenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        for ( const TweenDesc& desc : _listTween )
        {
            if ( desc._bAutoPlay )
                play( desc );
        }
    }

    void TweenComponent::onEndPlay()
    {
        _listActive.clear();
        Component::onEndPlay();
    }

    void TweenComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _listActive.empty() )
            return;
        const float32 deltaSeconds = context.getDeltaTime().count();
        for ( ActiveTween& active : _listActive )
        {
            active._elapsed = MathUtil::max( 0.0f, active._elapsed + deltaSeconds ); // 되감기 배속은 시작까지만 거스른다
        }
        // 값을 쓰면 같은 오브젝트의 다른 컴포넌트를 건드리므로 틱 뒤(같은 프레임)에 한다.
        context.deferPostTickOnComponent( *this, []( TweenComponent& self )
        { self.applyActive(); } );
    }

    void TweenComponent::play( const TweenDesc& desc )
    {
        VectorUtil::removeIf( _listActive, [&desc]( const ActiveTween& active )
        { return active._desc._path == desc._path; } );
        ActiveTween active{};
        active._desc = desc;
        _listActive.push_back( std::move( active ) );
    }

    uint32 TweenComponent::playGroup( const hashed_string& group )
    {
        uint32 startedCount = 0;
        for ( const TweenDesc& desc : _listTween )
        {
            if ( desc._group != group )
                continue;
            play( desc );
            ++startedCount;
        }
        return startedCount;
    }

    Subscription TweenComponent::registerFinished( const OnTweenFinishedDelegate& delegate )
    {
        return _finishedMulticast.add( delegate );
    }

    void TweenComponent::applyActive()
    {
        vector<TweenDesc> listFinished; // 도는 동안 틀면 목록이 다시 잡히므로 모았다가 뒤에 알리고 잇는다
        for ( ActiveTween& active : _listActive )
        {
            const TweenTiming::Sample sample = active._desc._timing.sample( active._elapsed );
            if ( sample._bStarted == false )
                continue;
            string_view path;
            Component*  pTarget = AnimatedPropertyUtil::findComponent( getOwner(), active._desc._path, path );
            if ( pTarget != nullptr && active._bCaptured == false )
                active._bCaptured = pTarget->readAnimatedValue( path, active._from );
            const bool bUsable = pTarget != nullptr && active._bCaptured;
            if ( bUsable == false )
            {
                SW_LOG_WARNING_ID( "Tween.TargetMissing", "[Tween] '%#' 의 대상 '%#' 을 찾지 못했거나 움직일 수 없는 값입니다", getOwner().getName().c_str(), active._desc._path.c_str() );
                active._bFinished = true;
                continue;
            }
            const float4& to = active._desc._to;
            const float32 arrTarget[AnimatedValue::kMaxChannelCount]{ to._x, to._y, to._z, to._w };
            AnimatedValue value = active._from;
            value._bUnset       = false;
            // 섞지 않는 값은 한 번만 돌면 끝에서, 반복이면 바퀴 가운데에서 바뀐다(끝에서만 바꾸면 반복 트윈이 깜빡이지 않는다).
            const float32 stepAt = active._desc._timing._loopMode == LoopMode::Once ? 1.0f : 0.5f;
            for ( uint32 index = 0; index < value._channelCount; ++index )
            {
                const float64 end = static_cast<float64>( arrTarget[index] );
                if ( value._bStep )
                    value._arrChannel[index] = sample._progress >= stepAt ? end : active._from._arrChannel[index];
                else
                    value._arrChannel[index] = active._from._arrChannel[index] + ( end - active._from._arrChannel[index] ) * static_cast<float64>( sample._weight );
            }
            (void)pTarget->writeAnimatedValue( path, value ); // false 는 값이 같은 프레임이다
            if ( sample._bFinished == false )
                continue;
            active._bFinished = true;
            listFinished.push_back( active._desc );
        }
        VectorUtil::removeIf( _listActive, []( const ActiveTween& active )
        { return active._bFinished; } );
        for ( const TweenDesc& desc : listFinished )
        {
            if ( desc._playOnFinish.empty() == false )
                (void)playGroup( desc._playOnFinish );
            _finishedMulticast.broadcast( desc ); // 마지막 — 듣는 쪽이 같은 경로를 다시 틀면 그것이 이긴다
        }
    }
} // namespace sw
