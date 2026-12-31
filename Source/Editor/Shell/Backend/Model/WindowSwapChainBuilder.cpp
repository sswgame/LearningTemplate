#include "pch.h"

#include "Editor/Shell/Backend/Model/WindowSwapChainBuilder.h"

#include "Editor/Base/EditorThreadAccess.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw::editor
{
    void WindowSwapChainBuilder::request( IRHIDevice& device, uint32 windowID, const RHISwapChainDesc& desc )
    {
        SW_ASSERT( isPending( windowID ) == false );
        if ( _worker.isRunning() == false )
            _worker.start( EditorThreadAccess::getKey(), "EditorWindowSwapChain", SW_DELEGATE_METHOD( DedicatedWorker<Job>::ProcessDelegate, &WindowSwapChainBuilder::buildOnWorker, this ) );

        // 메인 창에서 따르는 값(UI 포맷 · VSync)은 렌더 스레드와 어긋나지 않게 여기서 읽어 넘긴다.
        Job job{ &device, device.makeWindowSwapChainDesc( desc ), make_shared<BuildResult>() };
        _listPending.push_back( PendingWindow{ windowID, &device, job._pResult } );
        const bool bSubmitted = _worker.submit( job );
        SW_ASSERT( bSubmitted ); // 멈추는 쪽(`stop`)도 이 스레드라 방금 띄운 스레드는 받는다
        (void)bSubmitted;
    }

    bool WindowSwapChainBuilder::isPending( uint32 windowID ) const
    {
        for ( const PendingWindow& pending : _listPending )
        {
            if ( pending._windowID == windowID )
                return true;
        }
        return false;
    }

    bool WindowSwapChainBuilder::tryTakeBuilt( uint32& outWindowID, IRHISwapChain*& pOutSwapChain )
    {
        for ( size_t index = 0; index < _listPending.size(); ++index )
        {
            if ( _listPending[index]._pResult->getState() == AsyncLoadState::Pending )
                continue;
            outWindowID   = _listPending[index]._windowID;
            pOutSwapChain = takeAt( index );
            return true;
        }
        return false;
    }

    IRHISwapChain* WindowSwapChainBuilder::finish( uint32 windowID )
    {
        for ( size_t index = 0; index < _listPending.size(); ++index )
        {
            if ( _listPending[index]._windowID != windowID )
                continue;
            while ( _listPending[index]._pResult->getState() == AsyncLoadState::Pending )
            {
                ThreadUtil::dispatchSentWindowMessages();
                ThreadUtil::yield();
            }
            return takeAt( index );
        }
        return nullptr;
    }

    void WindowSwapChainBuilder::stop()
    {
        SW_ASSERT( _listPending.empty() );
        _worker.stop();
    }

    void WindowSwapChainBuilder::buildOnWorker( Job& job, bool /*bStopping*/ )
    {
        unique_ptr<IRHISwapChain>& pSwapChain = job._pResult->getValueToFill();
        pSwapChain                            = job._pDevice->buildSwapChain( job._desc );
        job._pResult->publish( pSwapChain != nullptr ? AsyncLoadState::Ready : AsyncLoadState::Failed );
    }

    IRHISwapChain* WindowSwapChainBuilder::takeAt( size_t index )
    {
        const PendingWindow taken = std::move( _listPending[index] );
        _listPending.erase( _listPending.begin() + static_cast<ptrdiff_t>( index ) );
        return taken._pDevice->attachSwapChain( std::move( taken._pResult->getValue() ) );
    }
} // namespace sw::editor
