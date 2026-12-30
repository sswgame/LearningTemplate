#include "pch.h"

#include "Engine/Base/Frame/EngineFrameListener.h"

namespace sw
{
    EngineFrameListenerList::EngineFrameListenerList()
        : _listListener{}
    {
    }

    EngineFrameListenerList::~EngineFrameListenerList() = default;

    Subscription EngineFrameListenerList::add( const EngineFrameListener& listener )
    {
        const bool bAnyBound = listener._onFrameBegin.isBound() || listener._onAfterSceneTick.isBound() || listener._onFrameEnd.isBound() || listener._onWindowClosed.isBound();
        if ( bAnyBound == false )
        {
            SW_LOG_ERROR_ID( "Engine.FrameListenerAllEmpty", "Frame hooks are all empty - nothing is registered" );
            return {};
        }
        // 묶음 하나를 항목 하나로 올린다 — 시점마다 맞는 칸을 부르고, 빈 칸 · 종료 코드가 없는 시점은 `kEngineFrameRunning` 이다.
        // 묶음(델리게이트 넷)은 공유 포인터로 잡는다. broadcast 는 부를 때마다 델리게이트를 복사하는데, 묶음을 값으로 잡으면 람다가 인라인 칸을 넘어 그 복사가 힙 할당이었다(시점 셋 × 구독마다).
        return _listListener.add( SW_DELEGATE_LAMBDA( FrameListenerDelegate, [pListener = make_shared<const EngineFrameListener>( listener )]( FramePoint point, const EngineFrameContext& context ) -> EngineFrameExit
        {
            const EngineFrameListener& listener = *pListener;
            switch ( point )
            {
                case FramePoint::FrameBegin:
                {
                    if ( listener._onFrameBegin.isBound() )
                        listener._onFrameBegin( context );
                    return kEngineFrameRunning;
                }
                case FramePoint::AfterSceneTick:
                {
                    if ( listener._onAfterSceneTick.isBound() )
                        listener._onAfterSceneTick( context );
                    return kEngineFrameRunning;
                }
                case FramePoint::FrameEnd:
                {
                    return listener._onFrameEnd.isBound() ? listener._onFrameEnd( context ) : kEngineFrameRunning;
                }
                case FramePoint::WindowClosed:
                {
                    return listener._onWindowClosed.isBound() ? listener._onWindowClosed( context ) : kEngineFrameRunning;
                }
            }
            return kEngineFrameRunning;
        } ) );
    }

    void EngineFrameListenerList::clear()
    {
        _listListener = FrameListenerList{}; // 남은 구독을 무효화하고 저장소를 놓는다
    }

    void EngineFrameListenerList::notifyFrameBegin( const EngineFrameContext& context )
    {
        _listListener.broadcast( FramePoint::FrameBegin, context );
    }

    void EngineFrameListenerList::notifyAfterSceneTick( const EngineFrameContext& context )
    {
        _listListener.broadcast( FramePoint::AfterSceneTick, context );
    }

    EngineFrameExit EngineFrameListenerList::notifyFrameEnd( const EngineFrameContext& context )
    {
        // 모든 관찰자를 부른다(멈추지 않는다). 여럿이 코드를 내면 처음 것의 코드다.
        EngineFrameExit exitCode = kEngineFrameRunning;
        (void)_listListener.broadcastUntil( [&exitCode]( const EngineFrameExit& observerExitCode )
        {
            exitCode = keepFirstExit( exitCode, observerExitCode );
            return false;
        }, FramePoint::FrameEnd, context );
        return exitCode;
    }

    EngineFrameExit EngineFrameListenerList::notifyWindowClosed( const EngineFrameContext& context )
    {
        // 처음으로 코드를 낸 관찰자에서 멈춘다.
        EngineFrameExit exitCode = kEngineFrameRunning;
        (void)_listListener.broadcastUntil( [&exitCode]( const EngineFrameExit& observerExitCode )
        {
            if ( observerExitCode == kEngineFrameRunning )
                return false;
            exitCode = observerExitCode;
            return true;
        }, FramePoint::WindowClosed, context );
        return exitCode;
    }
} // namespace sw
