#include "pch.h"

#include "Editor/Shell/Backend/Model/WindowSwapChainCloser.h"

#include "Editor/Shell/Backend/Model/EditorDrawReleaseQueue.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

namespace sw::editor
{
    void WindowSwapChainCloser::close( IRHIDevice& device, RenderThread* pRenderThread, EditorDrawReleaseQueue& drawReleaseQueue, IRHISwapChain& swapChain, DestroyWindowDelegate destroyWindow )
    {
        ClosingWindow window{};
        window._pDevice       = &device;
        window._pRenderThread = pRenderThread;
        window._pSwapChain    = &swapChain;
        window._pProgress     = make_shared<Progress>();
        window._destroyWindow = std::move( destroyWindow );
        // 콜백은 장치의 해제 큐를 비우는 중에 불린다. 거기서 스왑체인을 부수면 장치 대기가 다시 그 큐로 들어오므로 표시만 하고, 부수기는 `update` 가 명령으로 낸다.
        drawReleaseQueue.enqueue( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [pProgress = window._pProgress]()
        { pProgress->_bDrawn.store( true, std::memory_order_release ); } ) );
        _listClosing.push_back( std::move( window ) );
    }

    void WindowSwapChainCloser::close( IRHIDevice& device, RenderThread* pRenderThread, WindowSwapChainBuild build, DestroyWindowDelegate destroyWindow )
    {
        ClosingWindow window{};
        window._pDevice       = &device;
        window._pRenderThread = pRenderThread;
        window._build         = std::move( build );
        window._pProgress     = make_shared<Progress>();
        window._destroyWindow = std::move( destroyWindow );
        _listClosing.push_back( std::move( window ) );
    }

    void WindowSwapChainCloser::update()
    {
        for ( ClosingWindow& window : _listClosing )
        {
            if ( window._build.has_value() )
            {
                if ( window._build->isFinished() == false )
                    continue;
                takeBuild( window );
            }
            if ( window._bDestroyRequested == false && window._pProgress->_bDrawn.load( std::memory_order_acquire ) )
                requestDestroy( window );
            if ( window._pProgress->_bDestroyed.load( std::memory_order_acquire ) == false )
                continue;
            window._destroyWindow();
            window._bWindowDestroyed = true;
        }
        (void)VectorUtil::removeIf( _listClosing, []( const ClosingWindow& window )
        { return window._bWindowDestroyed; } );
    }

    void WindowSwapChainCloser::finish()
    {
        for ( ClosingWindow& window : _listClosing )
        {
            if ( window._build.has_value() )
                takeBuild( window );
            if ( window._bDestroyRequested == false )
                requestDestroy( window );
        }
        for ( ClosingWindow& window : _listClosing )
        {
            if ( window._pRenderThread != nullptr && window._pProgress->_bDestroyed.load( std::memory_order_acquire ) == false )
                window._pRenderThread->flushCommands();
            destroySwapChain( *window._pDevice, window._pSwapChain, *window._pProgress ); // 렌더 스레드가 멈추며 맡긴 명령을 버렸으면 여기서 부순다
            window._destroyWindow();
        }
        _listClosing.clear();
    }

    void WindowSwapChainCloser::takeBuild( ClosingWindow& window )
    {
        window._pSwapChain = window._build->take();
        window._build.reset();
        window._pProgress->_bDrawn.store( true, std::memory_order_release ); // 어느 스냅샷에도 실린 적이 없다
        if ( window._pSwapChain != nullptr )
            return;
        window._bDestroyRequested = true; // 짓지 못했다 — 부술 스왑체인이 없다
        window._pProgress->_bDestroyed.store( true, std::memory_order_release );
    }

    void WindowSwapChainCloser::requestDestroy( ClosingWindow& window )
    {
        window._bDestroyRequested = true;
        if ( window._pRenderThread == nullptr || window._pRenderThread->isAttached() == false )
        {
            destroySwapChain( *window._pDevice, window._pSwapChain, *window._pProgress );
            return;
        }
        window._pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pSwapChain = window._pSwapChain, pProgress = window._pProgress]( IRHIDevice& device )
        { destroySwapChain( device, pSwapChain, *pProgress ); } ) );
    }

    void WindowSwapChainCloser::destroySwapChain( IRHIDevice& device, IRHISwapChain* pSwapChain, Progress& progress )
    {
        if ( progress._bDestroyed.load( std::memory_order_acquire ) )
            return;
        device.destroySwapChain( pSwapChain );
        progress._bDestroyed.store( true, std::memory_order_release );
    }
} // namespace sw::editor
