#include "pch.h"

#include "Engine/Renderer/Extension/RenderExtensionRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"

namespace sw
{
    bool ExtensionDrawCollector::add( const ExtensionDrawElement& element )
    {
        if ( element._mesh.empty() )
        {
            SW_LOG_ERROR_ID( "ExtensionRenderPass.ExtensionDrawElementNo", "Extension draw element has no mesh id - the element is rejected" );
            return false;
        }
        if ( element._instanceCount == 0 || element._instanceCount > ExtensionDrawElement::kMaxInstanceCount )
        {
            SW_LOG_ERROR_ID( "ExtensionRenderPass.ExtensionDrawElementInstance", "Extension draw element '%#' has instance count %# (valid 1..%#) - the element is rejected", element._mesh.c_str(), element._instanceCount,
                             ExtensionDrawElement::kMaxInstanceCount );
            return false;
        }
        if ( element._constantCount > ExtensionDrawElement::kMaxConstantCount )
        {
            SW_LOG_ERROR_ID( "ExtensionRenderPass.ExtensionDrawElementConstants", "Extension draw element '%#' has %# constants (limit %#) - the element is rejected", element._mesh.c_str(), element._constantCount,
                             ExtensionDrawElement::kMaxConstantCount );
            return false;
        }
        _listElement.push_back( element );
        return true;
    }

    bool RenderExtensionRegistrySubsystem::registerExtension( IRenderExtension* pExtension )
    {
        if ( pExtension == nullptr )
            return false;
        // 선언은 모듈 코드라 잠금 밖에서 부른다.
        ExtensionEntry entry;
        entry._pExtension = pExtension;
        pExtension->declarePasses( entry._declaration );
        ScopedLock<mutex> lock{ _mutex };
        if ( VectorUtil::containsIf( _listExtension, [pExtension]( const ExtensionEntry& existing )
        { return existing._pExtension == pExtension; } ) )
            return false;
        _listExtension.push_back( std::move( entry ) );
        return true;
    }

    void RenderExtensionRegistrySubsystem::unregisterExtension( IRenderExtension* pExtension )
    {
        // flush: 렌더 스레드가 모듈 구간 안이면 그 구간이 끝나기를 기다린다. 이 잠금을 쥔 채 목록에서 빼므로, 뺀 뒤에는 렌더 스레드가 이 확장을 부르지 않는다.
        vector<ExtensionEntry> listRemoved;
        {
            ScopedLock<mutex> runLock{ _runMutex };
            ScopedLock<mutex> lock{ _mutex };
            for ( size_t index = 0; index < _listExtension.size(); ++index )
            {
                if ( _listExtension[index]._pExtension != pExtension )
                    continue;
                listRemoved.push_back( std::move( _listExtension[index] ) );
                _listExtension.erase( _listExtension.begin() + static_cast<ptrdiff_t>( index ) );
                break;
            }
        }
        listRemoved.clear(); // 실행 콜백의 소멸 코드는 이 함수를 부른 모듈 안에 있다 — 잠금 밖에서, 모듈이 내려가기 전에 놓는다
    }

    ExtensionSceneProxyID RenderExtensionRegistrySubsystem::addProxy( unique_ptr<IExtensionSceneProxy> pProxy )
    {
        if ( pProxy == nullptr )
            return ExtensionSceneProxyID{};
        ScopedLock<mutex>           lock{ _mutex };
        const ExtensionSceneProxyID id{ _proxyIDAllocator.allocate() };
        ProxyEntry                  entry;
        entry._id     = id;
        entry._pProxy = std::move( pProxy );
        _listProxy.push_back( std::move( entry ) );
        return id;
    }

    void RenderExtensionRegistrySubsystem::removeProxy( ExtensionSceneProxyID id )
    {
        unique_ptr<IExtensionSceneProxy> pRemoved;
        vector<PendingUpdate>            listDroppedUpdate;
        {
            ScopedLock<mutex> runLock{ _runMutex }; // flush
            ScopedLock<mutex> lock{ _mutex };
            for ( size_t index = 0; index < _listProxy.size(); ++index )
            {
                if ( _listProxy[index]._id == id )
                {
                    pRemoved = std::move( _listProxy[index]._pProxy );
                    _listProxy.erase( _listProxy.begin() + static_cast<ptrdiff_t>( index ) );
                    break;
                }
            }
            for ( size_t index = 0; index < _listPendingUpdate.size(); )
            {
                if ( _listPendingUpdate[index]._id == id )
                {
                    listDroppedUpdate.push_back( std::move( _listPendingUpdate[index] ) );
                    _listPendingUpdate.erase( _listPendingUpdate.begin() + static_cast<ptrdiff_t>( index ) );
                }
                else
                {
                    ++index;
                }
            }
        }
        // 소멸은 잠금 밖이다 — 프록시와 갱신 함수의 소멸 코드는 이 함수를 부른 모듈 안에 있다(모듈이 내려가기 전).
        pRemoved.reset();
        listDroppedUpdate.clear();
    }

    bool RenderExtensionRegistrySubsystem::enqueueProxyUpdate( ExtensionSceneProxyID id, ExtensionProxyUpdateFn update )
    {
        if ( update.isBound() == false )
            return false;
        ScopedLock<mutex> lock{ _mutex };
        bool              bFound{ false };
        for ( const ProxyEntry& entry : _listProxy )
        {
            bFound = bFound || entry._id == id;
        }
        if ( bFound == false )
            return false;
        PendingUpdate pending;
        pending._id     = id;
        pending._update = std::move( update );
        _listPendingUpdate.push_back( std::move( pending ) );
        return true;
    }

    void RenderExtensionRegistrySubsystem::applyPendingProxyUpdates()
    {
        // 렌더 스레드(RenderScope 안)다. 대기열을 통째로 꺼내 잠금 밖에서 적용한다 — 갱신 함수가 모듈 코드라 잠금을 쥔 채 부르지 않는다.
        vector<PendingUpdate> listUpdate;
        {
            ScopedLock<mutex> lock{ _mutex };
            listUpdate.swap( _listPendingUpdate );
        }
        for ( PendingUpdate& pending : listUpdate )
        {
            IExtensionSceneProxy* pProxy{ nullptr };
            {
                ScopedLock<mutex> lock{ _mutex };
                for ( ProxyEntry& entry : _listProxy )
                {
                    if ( entry._id == pending._id )
                        pProxy = entry._pProxy.get();
                }
            }
            if ( pProxy != nullptr )
                pending._update( *pProxy );
        }
    }

    void RenderExtensionRegistrySubsystem::copyDeclarations( ExtensionPassBuilder& outBuilder ) const
    {
        outBuilder.clear();
        ScopedLock<mutex> lock{ _mutex };
        for ( const ExtensionEntry& entry : _listExtension )
        {
            outBuilder.append( entry._declaration );
        }
    }

    void RenderExtensionRegistrySubsystem::copyProxies( vector<IExtensionSceneProxy*>& outList ) const
    {
        outList.clear();
        ScopedLock<mutex> lock{ _mutex };
        for ( const ProxyEntry& entry : _listProxy )
        {
            outList.push_back( entry._pProxy.get() );
        }
    }

    bool RenderExtensionRegistrySubsystem::recordFailureOnce( string_view key )
    {
        return _failureLogged.tryClaim( HashUtil::computeStringHash64( key, false ) );
    }

    RenderExtensionRegistration::RenderExtensionRegistration( RenderExtensionRegistrySubsystem& registry, IRenderExtension& extension )
        : _registry{ registry }
        , _pExtension{ &extension }
        , _bRegistered{ SW_FALSE }
    {
        _bRegistered = _registry.registerExtension( _pExtension ) ? SW_TRUE : SW_FALSE;
        // Reject: 같은 확장 객체의 둘째 등록이다. 풀기는 첫 등록이 쥐므로 둘째는 아무것도 쥐지 않고, 소멸해도 첫 등록을 풀지 않는다.
        if ( _bRegistered == SW_FALSE )
            reportRegistrationRejected( RegistrationResult::DuplicateName, "Module render extension", "(same instance)", nullptr, DuplicateNamePolicy::Reject );
    }

    RenderExtensionRegistration::~RenderExtensionRegistration()
    {
        if ( _bRegistered != SW_FALSE )
            _registry.unregisterExtension( _pExtension );
    }

    ExtensionSceneProxyRegistration::ExtensionSceneProxyRegistration( RenderExtensionRegistrySubsystem& registry, unique_ptr<IExtensionSceneProxy> pProxy )
        : _registry{ registry }
        , _id{ 0 }
    {
        _id = _registry.addProxy( std::move( pProxy ) );
    }

    ExtensionSceneProxyRegistration::~ExtensionSceneProxyRegistration()
    {
        if ( _id.isValid() )
            _registry.removeProxy( _id );
    }

    bool ExtensionSceneProxyRegistration::update( ExtensionProxyUpdateFn update )
    {
        if ( _id.isValid() == false )
            return false;
        return _registry.enqueueProxyUpdate( _id, std::move( update ) );
    }
} // namespace sw

namespace sw
{
    // 렌더러 폴더와 같이 클라이언트에만 있다(Server 타깃은 이 폴더를 짓지 않아 이 등록도 없다).
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( RenderExtensionRegistrySubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( RenderExtensionRegistrySubsystem ) );
} // namespace sw
