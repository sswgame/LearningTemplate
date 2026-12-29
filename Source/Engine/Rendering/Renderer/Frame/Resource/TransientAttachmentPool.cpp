#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Renderer/Frame/Resource/SharedTransientTexturePool.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 첨부 하나의 쉰 프레임 수를 한 프레임 나아가게 합니다. 놓을 때가 되면 true 입니다(그 프레임에 한 번).
         * @param inoutIdleFrames 쉰 프레임 수입니다. 이번 프레임에 쓰였으면 0 으로 돌아간다.
         */
        bool advanceIdleFrames( uint32& inoutIdleFrames, bool bUsedThisFrame )
        {
            inoutIdleFrames = bUsedThisFrame ? 0u : inoutIdleFrames + 1u;
            return inoutIdleFrames == TransientAttachmentPool::kIdleFramesBeforeRelease;
        }
    } // namespace

    TransientAttachmentPool::TransientAttachmentPool()
        : _mapAttachment{}
        , _mapForward{}
        , _clearedMutex{}
        , _listClearedThisFrame{}
        , _width{ 0 }
        , _height{ 0 }
        , _outputWidth{ 0 }
        , _outputHeight{ 0 }
        , _heap{ 0 }
        , _pSharedPool{ nullptr }
    {
    }

    void TransientAttachmentPool::setSharedPool( SharedTransientTexturePool* pSharedPool )
    {
        SW_ASSERT( _mapAttachment.empty() || _pSharedPool == pSharedPool );
        if ( _mapAttachment.empty() )
            _pSharedPool = pSharedPool;
    }

    RHITextureDesc TransientAttachmentPool::makeTextureDesc( RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, uint32 width, uint32 height, bool bUnorderedAccess )
    {
        RHITextureDesc desc{};
        desc._width              = width;
        desc._height             = height;
        desc._format             = format;
        desc._bIsRenderTarget    = bDepth ? SW_FALSE : SW_TRUE;
        desc._bIsDepthStencil    = bDepth ? SW_TRUE : SW_FALSE;
        desc._bIsShaderResource  = ops._sampleCount == 1 ? SW_TRUE : SW_FALSE; // 멀티샘플은 단일 샘플 첨부에 푼 뒤 읽는다
        desc._bIsUnorderedAccess = bUnorderedAccess ? SW_TRUE : SW_FALSE;
        desc._bIsTransient       = SW_TRUE;
        desc._clearDepth         = ops._clearDepth;
        desc._clearStencil       = ops._clearStencil;
        desc._clearColor         = ops._clearColor;
        desc._sampleCount        = ops._sampleCount;
        return desc;
    }

    bool TransientAttachmentPool::allocatePlaced( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, const RHIAttachmentOps& ops, RenderResolutionSpace space,
                                                  uint32 resolutionDivisor, uint64 heapBytes, uint64 offsetBytes )
    {
        if ( pDevice == nullptr || ContainerUtil::contains( _mapAttachment, name ) )
            return false;
        IRHIDevice& device = *pDevice;
        if ( _heap == nullptr )
            _heap = device.createTransientHeap( RHIResourceCreateKey{}, heapBytes );
        if ( _heap == nullptr )
            return false;
        RHITextureDesc desc           = makeTextureDesc( format, false, ops, computeScaledExtent( getExtent( space, true ), resolutionDivisor ),
                                                         computeScaledExtent( getExtent( space, false ), resolutionDivisor ), false );
        desc._placement               = RHITextureDesc::Placement{ _heap, offsetBytes };
        const RHITextureHandle handle = device.createTexture( RHIResourceCreateKey{}, desc );
        if ( handle == nullptr )
            return false;
        device.setTextureDebugName( handle, name.c_str() );
        const RHITextureSRVIndex srv = device.registerBindlessTexture( handle );
        Attachment               attachment{ handle, srv, kInvalidDescriptorIndex, desc._width, desc._height, format, ops };
        attachment._bPlaced    = 1;
        attachment._bViewSized = 1;
        attachment._space      = space;
        _mapAttachment.emplace( name, attachment );
        SW_PROFILE_COUNT( "RT.Frame.transientPlacements", 1 ); // 힙에 겹쳐 놓은 첨부 — 서술이 다른 첨부와 바이트를 나눈다
        return true;
    }

    void TransientAttachmentPool::setSize( uint32 renderWidth, uint32 renderHeight, uint32 outputWidth, uint32 outputHeight )
    {
        _width        = renderWidth;
        _height       = renderHeight;
        _outputWidth  = outputWidth;
        _outputHeight = outputHeight;
    }

    bool TransientAttachmentPool::allocate( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, RenderResolutionSpace space,
                                            uint32 resolutionDivisor, bool bUnorderedAccess, bool bShareable )
    {
        Attachment* const pAttachment = createSized( pDevice, name, format, bDepth, ops, computeScaledExtent( getExtent( space, true ), resolutionDivisor ),
                                                     computeScaledExtent( getExtent( space, false ), resolutionDivisor ), bUnorderedAccess, bShareable );
        if ( pAttachment == nullptr )
            return false;
        pAttachment->_bViewSized = 1;
        pAttachment->_space      = space;
        return true;
    }

    bool TransientAttachmentPool::allocateSized( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, uint32 width,
                                                 uint32 height, bool bUnorderedAccess, bool bShareable )
    {
        return createSized( pDevice, name, format, bDepth, ops, width, height, bUnorderedAccess, bShareable ) != nullptr;
    }

    TransientAttachmentPool::Attachment* TransientAttachmentPool::createSized( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops,
                                                                               uint32 width, uint32 height, bool bUnorderedAccess, bool bShareable )
    {
        if ( pDevice == nullptr )
            return nullptr;
        const auto existing = _mapAttachment.find( name );
        if ( existing != _mapAttachment.end() )
            return &existing->second;

        const RHITextureDesc desc = makeTextureDesc( format, bDepth, ops, width, height, bUnorderedAccess );
        // 지난 프레임 내용을 잇는 첨부는 빌리지 않는다 — 같은 서술의 다른 뷰가 덮고, 다음 프레임에 그 뷰의 그림을 이어 그린다.
        const bool bCanShare = bShareable && ops.usesPreviousFrameContent() == false;
        if ( bCanShare && _pSharedPool != nullptr )
        {
            const uint32 sharedIndex = _pSharedPool->allocate( *pDevice, desc, this, name.c_str() );
            if ( sharedIndex == constant::invalid_index::kUint32 )
            {
                if ( pDevice->isDeviceLost() == false ) // 잃은 장치에서 못 만든 것은 손실의 결과다(손실은 RHI 가 한 번 알렸다)
                    SW_LOG_WARNING_ID( "TransientAttachmentPool.FailedAllocateTransient", "Failed to allocate transient '%#'", name.c_str() );
                return nullptr;
            }
            const RHITextureSlot& sharedSlot = _pSharedPool->get( sharedIndex );
            Attachment            attachment{ sharedSlot._texture, sharedSlot._srv, sharedSlot._uav, desc._width, desc._height, format, ops };
            attachment._sharedIndex = sharedIndex;
            return &_mapAttachment.emplace( name, attachment ).first->second;
        }
        const RHITextureHandle handle = pDevice->createTexture( RHIResourceCreateKey{}, desc );
        if ( handle == nullptr )
        {
            if ( pDevice->isDeviceLost() == false )
                SW_LOG_WARNING_ID( "TransientAttachmentPool.FailedAllocateTransient", "Failed to allocate transient '%#'", name.c_str() );
            return nullptr;
        }
        pDevice->setTextureDebugName( handle, name.c_str() ); // 캡처 · DRED 가 파이프라인 XML 의 첨부 이름으로 보인다
        const RHITextureSRVIndex      srv = desc._bIsShaderResource != SW_FALSE ? pDevice->registerBindlessTexture( handle ) : kInvalidDescriptorIndex;
        const RHIUnorderedAccessIndex uav = bUnorderedAccess ? pDevice->registerBindlessTextureUAV( handle ) : kInvalidDescriptorIndex;
        SW_PROFILE_COUNT( "RT.Frame.transientAllocations", 1 ); // 새 첨부를 만들었다 — 풀이 재사용하지 못한 횟수
        return &_mapAttachment.emplace( name, Attachment{ handle, srv, uav, desc._width, desc._height, format, ops } ).first->second;
    }

    bool TransientAttachmentPool::allocateMemoryless( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, RenderResolutionSpace space,
                                                      uint32 resolutionDivisor )
    {
        if ( pDevice == nullptr )
            return false;
        if ( ContainerUtil::contains( _mapAttachment, name ) )
            return true;
        IRHIDevice&    device         = *pDevice;
        RHITextureDesc desc           = makeTextureDesc( format, bDepth, ops, computeScaledExtent( getExtent( space, true ), resolutionDivisor ),
                                                         computeScaledExtent( getExtent( space, false ), resolutionDivisor ), false );
        desc._bIsShaderResource       = SW_FALSE;
        desc._bIsMemoryless           = SW_TRUE;
        const RHITextureHandle handle = device.createTexture( RHIResourceCreateKey{}, desc );
        if ( handle == nullptr )
        {
            if ( device.isDeviceLost() == false )
                SW_LOG_WARNING_ID( "TransientAttachmentPool.FailedAllocateMemoryless", "Failed to allocate the memoryless attachment '%#'", name.c_str() );
            return false;
        }
        device.setTextureDebugName( handle, name.c_str() );
        Attachment attachment{ handle, kInvalidDescriptorIndex, kInvalidDescriptorIndex, desc._width, desc._height, format, ops };
        attachment._bViewSized  = 1;
        attachment._bMemoryless = 1;
        attachment._space       = space;
        _mapAttachment.emplace( name, attachment );
        // 메모리 없는 첨부가 아낀 바이트(같은 서술의 보통 텍스처 크기) — 타일 GPU 의 대역폭 · 메모리 절감 지표다
        RHITextureDesc committed     = desc;
        committed._bIsShaderResource = ops._sampleCount == 1 ? SW_TRUE : SW_FALSE;
        committed._bIsMemoryless     = SW_FALSE;
        SW_PROFILE_COUNT( "RT.Frame.memorylessBytes", device.getTextureAllocationInfo( committed )._sizeBytes );
        return true;
    }

    bool TransientAttachmentPool::allocateAlias( const hashed_string& name, const hashed_string& owner, const RHIAttachmentOps& ops )
    {
        if ( ContainerUtil::contains( _mapAttachment, name ) )
            return true;
        const auto ownerIt = _mapAttachment.find( owner );
        if ( ownerIt == _mapAttachment.end() || ownerIt->second._aliasOwner.empty() == false )
            return false;
        Attachment alias  = ownerIt->second;
        alias._ops        = ops;
        alias._idleFrames = 0;
        alias._aliasOwner = owner;
        _mapAttachment.emplace( name, alias );
        return true;
    }

    bool TransientAttachmentPool::releaseIfIdle( IRHIDevice* pDevice, const hashed_string& name, bool bUsedThisFrame )
    {
        const auto it         = _mapAttachment.find( name );
        const bool bNeverIdle = it == _mapAttachment.end() || it->second._ops.usesPreviousFrameContent();
        if ( bNeverIdle || advanceIdleFrames( it->second._idleFrames, bUsedThisFrame ) == false )
            return false;
        // 별칭은 텍스처를 빌렸을 뿐이다 — 이름만 지운다. 주인은 빌린 별칭이 남아 있으면 놓지 않는다(별칭이 아직 그 텍스처를 쓴다).
        if ( it->second._aliasOwner.empty() == false )
        {
            _mapAttachment.erase( it );
            return true;
        }
        for ( const auto& [otherName, other] : _mapAttachment )
        {
            if ( other._aliasOwner == name )
                return false;
        }
        // 앞 프레임들이 아직 GPU 에서 이 타깃을 읽을 수 있다 — 백엔드의 해제 큐가 그 프레임들이 끝난 뒤에 지운다(release 와 같은 길).
        releaseAttachment( pDevice, it->second );
        _mapAttachment.erase( it );
        return true;
    }

    const TransientAttachmentPool::Attachment& TransientAttachmentPool::find( const hashed_string& name ) const
    {
        static const Attachment kEmpty{};
        const auto              it = _mapAttachment.find( resolveName( name ) );
        return it != _mapAttachment.end() ? it->second : kEmpty;
    }

    RHITextureHandle TransientAttachmentPool::findTexture( const hashed_string& name ) const
    {
        const auto it = _mapAttachment.find( resolveName( name ) );
        return it != _mapAttachment.end() ? it->second._texture : nullptr;
    }

    const TransientAttachmentPool::Attachment* TransientAttachmentPool::findOwn( const hashed_string& name ) const
    {
        const auto it = _mapAttachment.find( name );
        return it != _mapAttachment.end() ? &it->second : nullptr;
    }

    hashed_string TransientAttachmentPool::resolveName( const hashed_string& name ) const
    {
        // 고리는 로드 검증이 막는다(출력은 그 패스만 쓰고 원본은 그 패스의 입력이다). 그래도 끝없이 돌지 않게 원본 수만큼만 따라간다.
        hashed_string resolved = name;
        for ( size_t step = 0; step < _mapForward.size(); ++step )
        {
            const auto it = _mapForward.find( resolved );
            if ( it == _mapForward.end() )
                break;
            resolved = it->second;
        }
        return resolved;
    }

    bool TransientAttachmentPool::forward( const hashed_string& name, const hashed_string& source )
    {
        const auto it = _mapForward.find( name );
        if ( it != _mapForward.end() )
        {
            if ( it->second == source )
                return false;
            it->second = source;
            return true;
        }
        _mapForward.emplace( name, source );
        return true;
    }

    bool TransientAttachmentPool::stopForward( const hashed_string& name )
    {
        const auto it = _mapForward.find( name );
        if ( it == _mapForward.end() )
            return false;
        _mapForward.erase( it );
        return true;
    }

    void TransientAttachmentPool::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr )
        {
            for ( auto& [name, attachment] : _mapAttachment )
            {
                releaseAttachment( pDevice, attachment );
                attachment._sharedIndex = constant::invalid_index::kUint32; // 돌려줬다 — 아래 clear 가 다시 돌려주지 않는다
            }
            // 놓인 텍스처가 각자 힙을 붙든다(미룬 파괴가 끝날 때까지) — 핸들은 텍스처 뒤에 바로 놓아도 된다.
            if ( _heap != nullptr )
                pDevice->releaseHandle( _heap );
        }
        clear();
    }

    void TransientAttachmentPool::releaseAttachment( IRHIDevice* pDevice, const Attachment& attachment )
    {
        // 별칭은 주인의 텍스처 · SRV 를 빌렸다 — 주인이 한 번만 놓는다.
        if ( attachment._aliasOwner.empty() == false )
            return;
        if ( attachment._sharedIndex != constant::invalid_index::kUint32 )
        {
            _pSharedPool->release( pDevice, attachment._sharedIndex, this );
            return;
        }
        if ( pDevice == nullptr )
            return;
        // 텍스처 SRV 인덱스다. 주의: 버퍼용 해제로 넘기면 버퍼 프리리스트가 오염되고, 그 자리를 다른 구조버퍼가
        // 차지해 살아 있는 패스 CB 슬롯이 STORAGE 세트로 바뀐다(Vulkan 검증 에러).
        if ( attachment._uav != kInvalidDescriptorIndex )
            pDevice->unregisterBindlessUAV( attachment._uav );
        if ( attachment._srv != kInvalidDescriptorIndex )
            pDevice->unregisterBindlessTexture( attachment._srv );
        if ( attachment._texture != nullptr )
            pDevice->releaseHandle( attachment._texture );
    }

    void TransientAttachmentPool::clear()
    {
        // 디바이스 없이 잊는 길이다 — 빌린 텍스처도 풀에서 잊어야 다음 디바이스에서 옛 핸들을 빌려 주지 않는다.
        for ( const auto& [name, attachment] : _mapAttachment )
        {
            if ( attachment._aliasOwner.empty() && attachment._sharedIndex != constant::invalid_index::kUint32 )
                _pSharedPool->release( nullptr, attachment._sharedIndex, this );
        }
        _mapAttachment.clear();
        _mapForward.clear();
        _width        = 0;
        _height       = 0;
        _outputWidth  = 0;
        _outputHeight = 0;
        _heap         = nullptr;
    }

    bool TransientAttachmentPool::markCleared( const hashed_string& key )
    {
        ScopedLock<mutex> lock{ _clearedMutex };
        return VectorUtil::addUnique( _listClearedThisFrame, key );
    }

    void TransientAttachmentPool::resetCleared()
    {
        ScopedLock<mutex> lock{ _clearedMutex };
        _listClearedThisFrame.clear();
    }
} // namespace sw
