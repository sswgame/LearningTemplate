#include "pch.h"

#include "Editor/Shell/Backend/Model/WindowSwapChainBuilder.h"

#include "Editor/Base/EditorThreadAccess.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

namespace sw::editor
{
    IRHISwapChain* WindowSwapChainBuild::take()
    {
        if ( _pRenderThread != nullptr && isFinished() == false )
        {
            _pRenderThread->flushCommands();
            createOnDevice( *_pDevice, _desc, *_pResult ); // 렌더 스레드가 멈추며 맡긴 명령을 버렸으면 여기서 만든다. 이미 끝났으면 그대로다
        }
        while ( isFinished() == false )
        {
            ThreadUtil::dispatchSentWindowMessages();
            ThreadUtil::yield();
        }
        Built& built = _pResult->getValue();
        return built._pBuilt != nullptr ? _pDevice->attachSwapChain( std::move( built._pBuilt ) ) : built._pAttached;
    }

    void WindowSwapChainBuild::createOnDevice( IRHIDevice& device, const RHISwapChainDesc& desc, Result& result )
    {
        if ( result.getState() != AsyncLoadState::Pending )
            return;
        IRHISwapChain* const pSwapChain    = device.createSwapChain( desc );
        result.getValueToFill()._pAttached = pSwapChain;
        result.publish( pSwapChain != nullptr ? AsyncLoadState::Ready : AsyncLoadState::Failed );
    }

    void WindowSwapChainBuilder::request( IRHIDevice& device, RenderThread* pRenderThread, uint32 windowID, const RHISwapChainDesc& desc )
    {
        SW_ASSERT( isPending( windowID ) == false );
        using Result = WindowSwapChainBuild::Result;
        WindowSwapChainBuild build{};
        build._windowID = windowID;
        build._pDevice  = &device;
        build._desc     = desc;
        build._pResult  = make_shared<Result>();
        if ( device.getCapabilities()._bThreadSafeSwapChainCreation == SW_FALSE )
        {
            if ( pRenderThread != nullptr && pRenderThread->isAttached() )
            {
                build._pRenderThread = pRenderThread;
                // 서술은 델리게이트 인라인 버퍼보다 커서 힙 사본으로 넘긴다.
                pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pDesc = make_shared<RHISwapChainDesc>( desc ), pResult = build._pResult]( IRHIDevice& renderDevice )
                { WindowSwapChainBuild::createOnDevice( renderDevice, *pDesc, *pResult ); } ) );
            }
            else
            {
                WindowSwapChainBuild::createOnDevice( device, desc, *build._pResult );
            }
            _listPending.push_back( std::move( build ) );
            return;
        }

        if ( _worker.isRunning() == false )
            _worker.start( EditorThreadAccess::getKey(), "EditorWindowSwapChain", SW_DELEGATE_METHOD( DedicatedWorker<Job>::ProcessDelegate, &WindowSwapChainBuilder::buildOnWorker, this ) );

        // 메인 창에서 따르는 값(UI 포맷 · VSync)은 렌더 스레드와 어긋나지 않게 여기서 읽어 넘긴다.
        Job job{ &device, device.makeWindowSwapChainDesc( desc ), build._pResult };
        _listPending.push_back( std::move( build ) );
        const bool bSubmitted = _worker.submit( job );
        SW_ASSERT( bSubmitted ); // 멈추는 쪽(`stop`)도 이 스레드라 방금 띄운 스레드는 받는다
        (void)bSubmitted;
    }

    bool WindowSwapChainBuilder::isPending( uint32 windowID ) const
    {
        for ( const WindowSwapChainBuild& build : _listPending )
        {
            if ( build._windowID == windowID )
                return true;
        }
        return false;
    }

    bool WindowSwapChainBuilder::tryTakeBuilt( uint32& outWindowID, IRHISwapChain*& pOutSwapChain )
    {
        for ( size_t index = 0; index < _listPending.size(); ++index )
        {
            if ( _listPending[index].isFinished() == false )
                continue;
            WindowSwapChainBuild build = removeAt( index );
            outWindowID                = build._windowID;
            pOutSwapChain              = build.take();
            return true;
        }
        return false;
    }

    IRHISwapChain* WindowSwapChainBuilder::finish( uint32 windowID )
    {
        optional<WindowSwapChainBuild> build = release( windowID );
        return build.has_value() ? build->take() : nullptr;
    }

    optional<WindowSwapChainBuild> WindowSwapChainBuilder::release( uint32 windowID )
    {
        for ( size_t index = 0; index < _listPending.size(); ++index )
        {
            if ( _listPending[index]._windowID == windowID )
                return removeAt( index );
        }
        return nullopt;
    }

    void WindowSwapChainBuilder::stop()
    {
        SW_ASSERT( _listPending.empty() );
        _worker.stop();
    }

    void WindowSwapChainBuilder::buildOnWorker( Job& job, bool /*bStopping*/ )
    {
        unique_ptr<IRHISwapChain>& pSwapChain = job._pResult->getValueToFill()._pBuilt;
        pSwapChain                            = job._pDevice->buildSwapChain( job._desc );
        job._pResult->publish( pSwapChain != nullptr ? AsyncLoadState::Ready : AsyncLoadState::Failed );
    }

    WindowSwapChainBuild WindowSwapChainBuilder::removeAt( size_t index )
    {
        WindowSwapChainBuild removed = std::move( _listPending[index] );
        _listPending.erase( _listPending.begin() + static_cast<ptrdiff_t>( index ) );
        return removed;
    }
} // namespace sw::editor
