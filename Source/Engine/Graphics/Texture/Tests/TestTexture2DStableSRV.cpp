/**
 * @file TestTexture2DStableSRV.cpp
 * @brief 텍스처 SRV 번호가 수명 내내 같은가(감사 R-6) — 예약한 번호의 첫 업로드 · 밉 올리기 · 렌더 타깃 크기 변경 · 실패한 업로드입니다.
 * @details 디바이스는 가짜(`RHIFakeDevice.h`)에 bindless 표만 흉내 내는 팩토리(`FakeBindlessFactory`)를 꽂는다. 머티리얼은 이 번호를 한 번 받아 쥐므로
 *          (`TextureLoadOperation::getStableSRV`) 번호가 바뀌면 옛 칸을 그린다 — 여기서 번호가 그대로이고 그 번호가 새 텍스처를 가리키는지 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Asset/Image/DDSLoader.h"
#include "Engine/Asset/Image/TextureMipLayout.h"
#include "Engine/Foundation/FrameTimeBudget.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHIBufferDesc.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Graphics/RHI/RHITransferTicket.h"
#include "Engine/Graphics/RHI/Tests/FakeRHIDevice.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"

using namespace sw;

namespace
{
    constexpr uint32 kFakeDeviceGeneration      = 1;
    constexpr uint32 kDXGIFormatR8G8B8A8Unorm   = 28;  ///< DXGI_FORMAT_R8G8B8A8_UNORM
    constexpr uint32 kStreamedTextureExtent     = 128; ///< 밉 0 — 밉 1(64)이 `Texture2D::kMinMipDropExtent` 라 스트리밍 기반은 밉 하나를 버린다
    constexpr uint32 kStreamedTextureMipCount   = 2;
    constexpr uint32 kRGBA8BytesPerPixel        = 4;
    constexpr uint32 kRenderTargetExtent        = 8;
    constexpr uint32 kResizedRenderTargetExtent = 16;

    /**
     * @brief bindless 표와 전송만 흉내 내는 팩토리입니다. 나머지 가상 함수는 쓰이지 않는다(호출되면 0 · false).
     * @details 표는 (번호, 텍스처) 목록이다. 예약한 번호는 살리기 전에는 산 칸이 아니다(`rebindBindlessTexture` 가 거절한다) — 실제 등록표(`RHIBindlessRegistry`)와 같다.
     */
    class FakeBindlessFactory final : public IRHIResourceFactory
    {
    public:
        struct Slot
        {
            RHITextureSRVIndex _index{ kInvalidDescriptorIndex };
            RHITextureHandle   _texture{ 0 };
        };

        vector<Slot>               _listLive;     ///< 산 칸
        vector<RHITextureSRVIndex> _listReserved; ///< 예약했고 아직 살리지 않은 번호
        uint32                     _nextIndex{ 1 };
        uint64                     _nextTexture{ 1 }; ///< 다음에 낼 텍스처 핸들의 packed 값
        uint64                     _nextSerial{ 1 };
        AsyncLoadState             _finalStatus{ AsyncLoadState::Ready }; ///< 모든 전송의 결과
        vector<RHITextureDesc>     _listDesc;                             ///< 만든 텍스처의 서술(칸 = packed 핸들 - 1) — 업로드 검사가 이 모양을 본다
        uint32                     _unregisterCount{ 0 };

        /** @brief 번호 @p index 가 가리키는 텍스처입니다(산 칸이 아니면 0). */
        RHITextureHandle findTexture( RHITextureSRVIndex index ) const
        {
            for ( const Slot& slot : _listLive )
            {
                if ( slot._index == index )
                    return slot._texture;
            }
            return nullptr;
        }

        RHITextureHandle createTexture2DNative( const RHITextureDesc& desc ) override
        {
            _listDesc.push_back( desc );
            return RHITextureHandle{ _nextTexture++ };
        }
        RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& ) override { return RHITransferSubmit::accepted( _nextSerial++, kFakeDeviceGeneration ); }
        AsyncLoadState    pollTransfer( RHITransferTicket ) override { return _finalStatus; }

        RHITextureSRVIndex registerBindlessTextureNative( RHITextureHandle texture ) override
        {
            const RHITextureSRVIndex index{ _nextIndex++ };
            _listLive.push_back( Slot{ index, texture } );
            return index;
        }
        bool rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override
        {
            for ( Slot& slot : _listLive )
            {
                if ( slot._index != index )
                    continue;
                slot._texture = texture;
                return true;
            }
            return false;
        }
        RHITextureSRVIndex reserveBindlessTextureIndexNative() override
        {
            const RHITextureSRVIndex index{ _nextIndex++ };
            _listReserved.push_back( index );
            return index;
        }
        bool activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override
        {
            for ( size_t at = 0; at < _listReserved.size(); ++at )
            {
                if ( _listReserved[at] != index )
                    continue;
                _listReserved.erase( _listReserved.begin() + static_cast<ptrdiff_t>( at ) );
                _listLive.push_back( Slot{ index, texture } );
                return true;
            }
            return false;
        }
        bool unregisterBindlessTextureNative( RHITextureSRVIndex index ) override
        {
            for ( size_t at = 0; at < _listLive.size(); ++at )
            {
                if ( _listLive[at]._index != index )
                    continue;
                _listLive.erase( _listLive.begin() + static_cast<ptrdiff_t>( at ) );
                ++_unregisterCount;
                return true;
            }
            return false;
        }

        RHITransferSubmit      submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& ) override { return RHITransferSubmit::rejected(); }
        RHITransferSubmit      submitTextureReadbackNative( const RHICheckedTextureReadback& ) override { return RHITransferSubmit::rejected(); }
        bool                   takeTextureReadback( RHITransferTicket, vector<uint8>& ) override { return false; }
        void                   discardTextureReadback( RHITransferTicket ) override {}
        RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc&, const RHICompiledGraphicsStages& ) override { return nullptr; }
        RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage&, string_view ) override { return nullptr; }
        RHIBufferHandle        createConstantBufferNative( uint32 ) override { return nullptr; }
        RHIBufferHandle        createConstantBufferPageNative( uint32 ) override { return nullptr; }
        uint64                 findBufferAccessBytesNative( RHIBufferHandle ) const override { return 0; }
        void                   writeConstantBufferSliceNative( const RHICheckedBufferWrite& ) override {}
        RHIBufferHandle        createStructuredBufferNative( uint32, uint32 ) override { return nullptr; }
        RHISubmitResult        updateBufferRegionsNative( const RHICheckedBufferRegions& ) override { return RHISubmitResult::Accepted; }
        RHIBufferHandle        createVertexBufferNative( const void*, uint32 ) override { return nullptr; }
        RHIBufferHandle        createGPUVertexBufferNative( uint32 ) override { return nullptr; }
        RHIBufferHandle        createIndexBufferNative( const void*, uint32 ) override { return nullptr; }
        RHIBufferHandle        createReadbackBufferNative( uint32, uint32 ) override { return nullptr; }
        [[nodiscard]] bool     readReadbackBufferNative( RHIBufferHandle, uint32, void* ) override { return false; }
        uint64                 findAllocationBytesNative( RHIBufferHandle ) const override { return kRHIMemoryUnknownBytes; }
        uint64                 findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& ) const override { return kRHIMemoryUnknownBytes; }
        bool                   describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override
        {
            const uint64 slot = texture.getPacked() - 1;
            if ( texture == nullptr || slot >= _listDesc.size() )
                return false;
            const RHITextureDesc& desc    = _listDesc[static_cast<size_t>( slot )];
            outInfo._format               = desc._format;
            outInfo._width                = desc._width;
            outInfo._height               = desc._height;
            outInfo._mipLevels            = desc._mipLevels;
            outInfo._arraySize            = desc._arraySize;
            outInfo._dimension            = desc._dimension;
            outInfo._bRenderTarget        = desc._bIsRenderTarget;
            outInfo._bShaderResource      = SW_TRUE;
            outInfo._bUnorderedAccess     = SW_TRUE;
            outInfo._bFirstUploadComplete = SW_TRUE;
            return true;
        }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& ) override { return kInvalidDescriptorIndex; }
        bool                    unregisterBindlessResourceNative( RHIBufferSRVIndex ) override { return true; }
        RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
        RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle ) override { return kInvalidDescriptorIndex; }
        bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex ) override { return true; }

    protected:
        [[nodiscard]] bool destroyBufferNative( RHIBufferHandle, RHIReleasedResource& ) override { return true; }
        [[nodiscard]] bool destroyTextureNative( RHITextureHandle, RHIReleasedResource& ) override { return true; }
        [[nodiscard]] bool destroyPipelineStateNative( RHIPipelineStateHandle, RHIReleasedResource& ) override { return true; }
    };

    /** @brief 아래쪽 밉 하나를 버릴 수 있는 RGBA8 이미지(128 → 64)입니다 — 스트리밍 기반은 밉 1 만 먼저 올린다. */
    DDSImageData makeStreamedImage()
    {
        DDSImageData image;
        image._width      = kStreamedTextureExtent;
        image._height     = kStreamedTextureExtent;
        image._mipCount   = kStreamedTextureMipCount;
        image._dxgiFormat = kDXGIFormatR8G8B8A8Unorm;
        const uint32 mip0 = kStreamedTextureExtent * kStreamedTextureExtent * kRGBA8BytesPerPixel;
        image._bytes.assign( mip0 + mip0 / 4u, 0u );
        return image;
    }
} // namespace

/**
 * @brief [Texture2DStableSRVTest] 위쪽 밉을 올려도 SRV 번호가 그대로이고 그 번호가 새 텍스처를 가리킨다(언리얼 `RHIUpdateTextureReference`).
 * @details 변이: `finishUpgradeResidency` 가 새 번호를 등록하면(예전 길) 번호가 바뀌어 첫 단언이 진다. 번호를 다시 묶지 않으면 두 번째 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, PromotionKeepsSRV )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory = &factory;
    const DDSImageData image = makeStreamedImage();
    Texture2D          texture;
    SW_REQUIRE_TRUE( texture.loadFromImage( &device, "textures/streamed.dds", image, TextureResidency::StreamingBase, 0 ) );
    SW_REQUIRE_FALSE( texture.isFullyResident() );
    const RHITextureSRVIndex srv     = texture.getSRV();
    const RHITextureHandle   lowMips = texture.getHandle();
    // 올리기 줄은 바이트를 쥐지 않고 밉 범위를 다시 읽는다(MR-2) — 여기서는 그 범위를 이미지에서 잘라 넘긴다.
    const TextureMipLayout layout   = Texture2D::makeMipLayout( image );
    const uint32           firstMip = Texture2D::computeUpgradeFirstMip( layout, 0 );
    uint64                 offset{ 0 };
    uint64                 size{ 0 };
    layout.getRange( firstMip, static_cast<uint32>( layout._listMip.size() ) - firstMip, offset, size );
    vector<uint8> mipBytes;
    mipBytes.assign( image._bytes.begin() + static_cast<ptrdiff_t>( offset ), image._bytes.begin() + static_cast<ptrdiff_t>( offset + size ) );
    SW_REQUIRE_TRUE( texture.beginUploadMips( &device, layout, firstMip, mipBytes, 0, true ) == Texture2DUploadStep::Submitted );
    SW_EXPECT_EQUAL( static_cast<size_t>( size ), mipBytes.size() ); // 바이트는 부른 쪽에 돌아온다
    Texture2DRetiredResource retired{};
    SW_REQUIRE_TRUE( texture.finishUpgradeResidency( &device, true, retired ) == AsyncLoadState::Ready );

    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), factory.findTexture( srv ) );
    SW_EXPECT_TRUE( texture.getHandle() != lowMips );
    SW_EXPECT_EQUAL( lowMips, retired._handle );              // 옛 텍스처만 해제 줄로 간다
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, retired._srv ); // 번호는 그대로 산다
    SW_EXPECT_TRUE( texture.isFullyResident() );
    texture.releaseRHI( &device );
}

/**
 * @brief [Texture2DStableSRVTest] 로드를 시작할 때 예약한 번호는 업로드 전에도 안정 번호이고, 업로드가 끝나면 같은 번호가 새 텍스처를 가리킨다.
 * @details 변이: `finishUpload` 가 지키던 번호를 보지 않고 새로 등록하면 첫 업로드 뒤 번호가 바뀌어 진다. 살리기(`activateReservedBindlessTextures`)를 빼면
 *          다시 묶기가 산 칸이 아닌 번호를 거절해 업로드가 실패한다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, ReservedIndexIsReboundOnUpload )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory             = &factory;
    const RHITextureHandle   placeholder = factory.createTexture2DNative( RHITextureDesc{} ); // 로드 중 텍스처
    const RHITextureSRVIndex reserved    = device.reserveBindlessTexture( placeholder );
    SW_REQUIRE_TRUE( reserved != kInvalidDescriptorIndex );
    Texture2D texture;
    texture.attachReservedSRV( reserved, &device );
    SW_EXPECT_EQUAL( reserved, texture.getStableSRV() ); // 올리기 전에도 머티리얼이 쥘 번호가 있다

    SW_REQUIRE_TRUE( texture.createRenderTarget( &device, "rendertarget/stable", kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );
    SW_EXPECT_EQUAL( reserved, texture.getSRV() );
    SW_EXPECT_EQUAL( reserved, texture.getStableSRV() );
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, texture.getKeptSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), factory.findTexture( reserved ) );
    texture.releaseRHI( &device );
    SW_EXPECT_TRUE( factory.findTexture( reserved ) == nullptr ); // 텍스처를 내리면 번호도 놓는다
}

/**
 * @brief [Texture2DStableSRVTest] 렌더 타깃 크기를 바꿔도 SRV 번호가 그대로이고 그 번호가 새 타깃을 가리킨다(`TextureCache::resizeRenderTarget` 의 길).
 * @details 변이: `detachRHIKeepingSRV` 가 번호를 해제 줄로 보내면(예전 길) 다시 만든 타깃이 새 번호를 받아 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, ResizeKeepsSRV )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory = &factory;
    Texture2D texture;
    SW_REQUIRE_TRUE( texture.createRenderTarget( &device, "rendertarget/resized", kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );
    const RHITextureSRVIndex srv = texture.getSRV();
    Texture2DRetiredResource retired{};
    texture.detachRHIKeepingSRV( &device, retired );
    SW_EXPECT_EQUAL( srv, texture.getStableSRV() ); // 다시 만드는 동안에도 같은 번호다
    SW_REQUIRE_TRUE( texture.createRenderTarget( &device, "rendertarget/resized", kResizedRenderTargetExtent, kResizedRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );

    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), factory.findTexture( srv ) );
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, retired._srv );
    texture.releaseRHI( &device );
}

/**
 * @brief [Texture2DStableSRVTest] 올라가 있던 CPU 텍스처는 장치가 바뀌면 되살아나고, 아무도 쓰지 않아 내린 것은 되살지 않는다
 * @details 변이: `initRHI` 가 CPU 텍스처를 건너뛰면(예전 길) 핸들로 쥔 쪽(표면 변형 · 번짐 굽기)의 텍스처가 장치 교체 뒤 사라져 첫 단언이 진다.
 *          정체를 핸들 값으로 두면 새 장치가 같은 값을 내 번호 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, DeviceChangeRestoresCPUTexture )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory = &factory;
    FakeBindlessFactory newFactory;
    test::FakeRHIDevice newDevice;
    newDevice._pResourceFactory = &newFactory;
    Texture2D texture;
    texture.setCPUBytes( "cpu/restored", 2u, 2u, vector<uint8>( 2u * 2u * kRGBA8BytesPerPixel, 255u ) );
    SW_REQUIRE_TRUE( texture.initRHI( &device ) );
    SW_EXPECT_FALSE( texture.isRHIValid() ); // 아무도 빌리지 않았다
    SW_REQUIRE_TRUE( texture.loadFromCPUBytes( &device ) );
    const RHITextureHandle oldHandle = texture.getHandle();
    const uint32           oldSerial = texture.getResidencySerial();

    texture.releaseRHI( &device ); // 장치가 내려간다
    SW_REQUIRE_TRUE( texture.initRHI( &newDevice ) );
    SW_REQUIRE_TRUE( texture.isRHIValid() );
    SW_EXPECT_EQUAL( oldHandle, texture.getHandle() ); // 새 장치의 핸들 표는 처음부터 센다 — 핸들로는 바뀐 것을 모른다
    SW_EXPECT_TRUE( texture.getResidencySerial() != oldSerial );

    texture.releaseUnused( &newDevice );
    SW_REQUIRE_TRUE( texture.initRHI( &device ) );
    SW_EXPECT_FALSE( texture.isRHIValid() );
}

/**
 * @brief [Texture2DStableSRVTest] 올리는 사이 장치가 바뀌면 진행 중이던 로드는 실패하지 않고 새 장치에 다시 낸다
 * @details 변이: 낸 업로드가 없는 것을 실패로 치면(예전 길) 로딩 중 백엔드를 바꾼 장면의 텍스처가 누락 체커로 굳는다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, DeviceChangeResubmitsLoadInFlight )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory = &factory;
    factory._finalStatus     = AsyncLoadState::Pending; // 옛 장치는 끝내지 못했다
    FakeBindlessFactory newFactory;
    test::FakeRHIDevice newDevice;
    newDevice._pResourceFactory = &newFactory;
    constexpr string_view kPath = "rendertarget/test_device_change";
    TextureCache          cache;
    cache.bindDevice( &device );
    cache.declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    TextureHandle load = cache.request( kPath, AssetLoadStart::OnCallingThread, TextureStreamingGroup::NeverStream );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    SW_REQUIRE_FALSE( load.isReady() );
    Texture2D* const pTexture = load.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pTexture );
    SW_REQUIRE_TRUE( pTexture->hasUploadInFlight() );

    pTexture->releaseRHI( &device ); // 장치가 내려간다
    cache.bindDevice( &newDevice );
    (void)cache.completePendingLoads( &newDevice, FrameCountLimit::fromCount( 1 ) ); // 다시 낸다
    (void)cache.completePendingLoads( &newDevice, FrameCountLimit::fromCount( 1 ) );
    SW_EXPECT_FALSE( load.hasFailed() );
    SW_EXPECT_TRUE( load.isReady() );
    SW_EXPECT_TRUE( pTexture->isRHIValid() );
    load.reset(); // 새 장치가 살아 있을 때 놓는다
}

/**
 * @brief [Texture2DStableSRVTest] 렌더 타깃 색 공간은 먼저 빌린 텍스처에도 걸리고, 다른 공간으로 다시 알리면 오류를 남기고 먼저 알린 것을 지킨다
 * @details 변이: 알림이 이미 만든 텍스처에 걸지 않으면 머티리얼이 먼저 빌린 미니맵이 `Undeclared` 로 남아 첫 단언이 진다. 충돌에서 덮어쓰면 마지막 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, RenderTargetColorSpaceFollowsDeclaration )
{
    SW_EXPECT_LOG( "TextureCache.RenderTargetColorSpaceConflict" );
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory    = &factory;
    constexpr string_view kPath = "rendertarget/test_color_space";
    TextureCache          cache;
    cache.bindDevice( &device );
    TextureHandle load = cache.request( kPath, AssetLoadStart::OnCallingThread, TextureStreamingGroup::NeverStream ); // 알리기 전에 빌린다(머티리얼이 먼저)
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    Texture2D* const pTexture = load.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pTexture );
    cache.declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    SW_EXPECT_TRUE( pTexture->getRenderTargetColorSpace() == RenderTargetColorSpace::Linear );
    SW_EXPECT_TRUE( Texture2D::isSampledLinear( RHIFormat::R8G8B8A8_UNORM, pTexture->getRenderTargetColorSpace() ) );
    SW_EXPECT_FALSE( Texture2D::isSampledLinear( RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::DisplaySignal ) );

    cache.declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::DisplaySignal );
    SW_EXPECT_TRUE( pTexture->getRenderTargetColorSpace() == RenderTargetColorSpace::Linear );
    pTexture->releaseRHI( &device ); // 장치가 내려간다 — 올린 텍스처를 장치 없이 지우지 않는다
    load.reset();
}

/**
 * @brief [Texture2DStableSRVTest] 셰이더로 가는 머티리얼 텍스처 번호(`Texture2D::getMaterialTextureIndex`)는 표시 신호 렌더 타깃에만 표지를 얹고, 알림 전에는 기다린다고 알린다
 * @details 맨 번호(`IRHIDevice::getRawMaterialTextureIndex`)는 private 이라 데칼 · 렌즈 플레어 · 머티리얼이 이 입구를 거친다. 에뮬 장치라 번호는 칸 서수다.
 *          변이: 알리기 전(`Undeclared`)에도 얹으면 나중에 Linear 로 알릴 카메라 텍스처를 셰이더가 두 번 풀어 첫 단언이 진다. 기다림을 알리지 않으면 담은 쪽이 다시 담지 않아 둘째가,
 *          Linear 에 얹으면 셋째가, 표시 신호에 얹지 않으면 넷째가, 텍스처를 모르는 번호(누락 체커)에 얹으면 다섯째가 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, MaterialTextureIndexTagsDisplaySignalOnly )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory      = &factory;
    constexpr string_view kLinear = "rendertarget/test_tag_linear";
    constexpr string_view kSignal = "rendertarget/test_tag_signal";
    constexpr uint32      kIndex  = 7u; // 에뮬 장치의 칸 서수
    TextureCache          cache;
    cache.bindDevice( &device );
    TextureHandle linearLoad = cache.request( kLinear, AssetLoadStart::OnCallingThread, TextureStreamingGroup::NeverStream );
    TextureHandle signalLoad = cache.request( kSignal, AssetLoadStart::OnCallingThread, TextureStreamingGroup::NeverStream );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 2 ) ); // 렌더 타깃 둘을 만들어 낸다
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 2 ) ); // 끝남을 보고 번호를 등록한다(자리 텍스처가 없는 동기 요청은 미리 예약한 번호가 없다)
    SW_REQUIRE_TRUE( linearLoad.isReady() && signalLoad.isReady() );
    const Texture2D* const pLinear = linearLoad.getOperation()->getTexture();
    const Texture2D* const pSignal = signalLoad.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pLinear );
    SW_REQUIRE_NOT_NULL( pSignal );
    const RHITextureSRVIndex signalSRV = pSignal->getStableSRV();
    SW_REQUIRE_TRUE( signalSRV != kInvalidDescriptorIndex );
    SW_EXPECT_EQUAL( Texture2D::getMaterialTextureIndex( device, signalSRV, kIndex, pSignal ), kIndex );
    SW_EXPECT_TRUE( Texture2D::isAwaitingColorSpace( string( kSignal ), pSignal ) );
    cache.declareRenderTarget( kLinear, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    cache.declareRenderTarget( kSignal, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::DisplaySignal );
    SW_EXPECT_FALSE( Texture2D::isAwaitingColorSpace( string( kSignal ), pSignal ) );
    SW_EXPECT_EQUAL( Texture2D::getMaterialTextureIndex( device, pLinear->getStableSRV(), kIndex, pLinear ), kIndex );
    SW_EXPECT_EQUAL( Texture2D::getMaterialTextureIndex( device, signalSRV, kIndex, pSignal ), kIndex | shaderslot::kMaterialTextureDisplaySignalBit );
    SW_EXPECT_EQUAL( Texture2D::getMaterialTextureIndex( device, signalSRV, kIndex, nullptr ), kIndex );
    SW_EXPECT_EQUAL( Texture2D::getMaterialTextureIndex( device, kInvalidDescriptorIndex, kIndex, pSignal ), static_cast<uint32>( kInvalidDescriptorIndex ) );
    linearLoad.reset();
    signalLoad.reset();
}

/**
 * @brief [Texture2DStableSRVTest] 업로드가 실패해도 지키던 번호는 남는다 — 부르는 쪽(`TextureLoadOperation`)이 그 번호를 누락 체커로 다시 묶는다.
 * @details 변이: 실패 갈래가 `releaseRHI` 로 번호까지 놓으면 그 번호를 쥔 머티리얼이 다른 텍스처가 받은 칸을 그린다 — 지키는 번호가 비어 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, FailedUploadKeepsReservedSRV )
{
    SW_EXPECT_LOG( "Texture.UploadIncomplete" );
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory             = &factory;
    const RHITextureHandle   placeholder = factory.createTexture2DNative( RHITextureDesc{} );
    const RHITextureSRVIndex reserved    = device.reserveBindlessTexture( placeholder );
    SW_REQUIRE_TRUE( reserved != kInvalidDescriptorIndex );
    Texture2D texture;
    texture.attachReservedSRV( reserved, &device );
    factory._finalStatus = AsyncLoadState::Failed;

    SW_EXPECT_FALSE( texture.createRenderTarget( &device, "rendertarget/failed", kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );
    SW_EXPECT_EQUAL( reserved, texture.getKeptSRV() );
    SW_EXPECT_EQUAL( reserved, texture.getStableSRV() );
    SW_EXPECT_EQUAL( 0u, factory._unregisterCount );
    texture.releaseRHI( &device ); // 텍스처를 내리면 지키던 번호도 놓는다
    SW_EXPECT_EQUAL( 1u, factory._unregisterCount );
}

/**
 * @brief [Texture2DStableSRVTest] 밉을 내려도(R6-6) SRV 번호가 그대로이고 그 번호가 작은 새 텍스처를 가리킨다 — 다시 올릴 위쪽 밉 수가 남는다(언리얼 `FTexture2DStreamOut`)
 * @details 변이: 내리기가 새 번호를 등록하면 첫 단언이, `finishUpgradeResidency` 가 위쪽 밉 수를 0 으로 두면 마지막 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, DemotionKeepsSRV )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory = &factory;
    const DDSImageData image = makeStreamedImage();
    Texture2D          texture;
    SW_REQUIRE_TRUE( texture.loadFromImage( &device, "textures/demoted.dds", image, TextureResidency::Full, 0 ) );
    SW_REQUIRE_TRUE( texture.isFullyResident() );
    const RHITextureSRVIndex srv      = texture.getSRV();
    const RHITextureHandle   fullMips = texture.getHandle();
    const TextureMipLayout   layout   = Texture2D::makeMipLayout( image );
    const uint32             target   = kStreamedTextureMipCount - 1u; // 가장 작은 밉만 남긴다
    uint64                   offset{ 0 };
    uint64                   size{ 0 };
    layout.getRange( target, 1u, offset, size );
    vector<uint8> mipBytes;
    mipBytes.assign( image._bytes.begin() + static_cast<ptrdiff_t>( offset ), image._bytes.begin() + static_cast<ptrdiff_t>( offset + size ) );
    SW_REQUIRE_TRUE( texture.beginUploadMips( &device, layout, target, mipBytes, 0, true ) == Texture2DUploadStep::Submitted );
    Texture2DRetiredResource retired{};
    SW_REQUIRE_TRUE( texture.finishUpgradeResidency( &device, true, retired ) == AsyncLoadState::Ready );

    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), factory.findTexture( srv ) );
    SW_EXPECT_EQUAL( fullMips, retired._handle ); // 큰 텍스처는 해제 줄로 간다
    SW_EXPECT_EQUAL( 1u, texture.getMipCount() );
    SW_EXPECT_EQUAL( target, texture.getStreamedMipCount() );
    texture.releaseRHI( &device );
}

/**
 * @brief [Texture2DStableSRVTest] 첫 로드를 꼬리 밉 구간만으로 올리고(MR-3), 위쪽 밉 구간을 받아 같은 SRV 번호로 다 올린다 — 머리 + 꼬리만 읽어도 결과가 전체 읽기와 같다
 * @details 변이: `beginUploadTail` 이 위쪽 밉 수를 0 으로 두면 올리기 줄이 이 텍스처를 고르지 않아(`isFullyResident`) 첫 단언 묶음이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, FirstLoadReadsTailOnly )
{
    FakeBindlessFactory factory;
    test::FakeRHIDevice device;
    device._pResourceFactory        = &factory;
    const DDSImageData     image    = makeStreamedImage();
    const TextureMipLayout layout   = Texture2D::makeMipLayout( image );
    const uint32           tailMip  = Texture2D::computeResidentFirstMip( layout );
    const uint32           mipCount = static_cast<uint32>( layout._listMip.size() );
    SW_REQUIRE_EQUAL( 1u, tailMip ); // 128 → 64 — 64 가 `kMinMipDropExtent` 라 밉 하나를 버린다
    const auto copyMipRange = [&image, &layout]( uint32 firstMip, uint32 count )
    {
        uint64 offset{ 0 };
        uint64 size{ 0 };
        layout.getRange( firstMip, count, offset, size );
        vector<uint8> bytes;
        bytes.assign( image._bytes.begin() + static_cast<ptrdiff_t>( offset ), image._bytes.begin() + static_cast<ptrdiff_t>( offset + size ) );
        return bytes;
    };

    vector<uint8> tailBytes = copyMipRange( tailMip, mipCount - tailMip );
    Texture2D     texture;
    SW_REQUIRE_TRUE( texture.beginUploadTail( &device, "textures/tail.dds", layout, tailMip, tailBytes, 0, true ) == Texture2DUploadStep::Submitted );
    SW_REQUIRE_TRUE( texture.finishUpload( &device, true ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( mipCount - tailMip, texture.getMipCount() );
    SW_EXPECT_EQUAL( tailMip, texture.getStreamedMipCount() );
    SW_EXPECT_FALSE( texture.isFullyResident() );
    const RHITextureSRVIndex srv = texture.getSRV();

    vector<uint8> topBytes = copyMipRange( 0, mipCount );
    SW_REQUIRE_TRUE( texture.beginUploadMips( &device, layout, 0, topBytes, 0, true ) == Texture2DUploadStep::Submitted );
    Texture2DRetiredResource retired{};
    SW_REQUIRE_TRUE( texture.finishUpgradeResidency( &device, true, retired ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_TRUE( texture.isFullyResident() );
    SW_EXPECT_EQUAL( mipCount, texture.getMipCount() );
    texture.releaseRHI( &device );
}
