/**
 * @file TestTexture2DStableSRV.cpp
 * @brief 텍스처 SRV 번호가 수명 내내 같은가(감사 R-6) — 예약한 번호의 첫 업로드 · 밉 올리기 · 렌더 타깃 크기 변경 · 실패한 업로드입니다.
 * @details 디바이스는 bindless 표만 흉내 내는 가짜(`FakeBindlessFactory.h`)다. 머티리얼은 이 번호를 한 번 받아 쥐므로
 *          (`TextureLoadOperation::getStableSRV`) 번호가 바뀌면 옛 칸을 그린다 — 여기서 번호가 그대로이고 그 번호가 새 텍스처를 가리키는지 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Image/DDSTestFormat.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Texture/FakeBindlessFactory.h"
#include "Unit/Engine/Rendering/Graphics/Texture/Texture2DTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Texture/TextureCacheTestAccess.h"

SW_TEST_FILE_BEGIN( TestTexture2DStableSRV )

using namespace sw;
using sw::test::FakeBindlessFactory;

namespace
{
    constexpr uint32 kStreamedTextureExtent     = 128; ///< 밉 0 — 밉 1(64)이 `Texture2D::kMinMipDropExtent` 라 스트리밍 기반은 밉 하나를 버린다
    constexpr uint32 kStreamedTextureMipCount   = 2;
    constexpr uint32 kRGBA8BytesPerPixel        = 4;
    constexpr uint32 kRenderTargetExtent        = 8;
    constexpr uint32 kResizedRenderTargetExtent = 16;

    /** @brief 아래쪽 밉 하나를 버릴 수 있는 RGBA8 이미지(128 → 64)입니다 — 스트리밍 기반은 밉 1 만 먼저 올린다. */
    DDSImageData makeStreamedImage()
    {
        DDSImageData image;
        image._width      = kStreamedTextureExtent;
        image._height     = kStreamedTextureExtent;
        image._mipCount   = kStreamedTextureMipCount;
        image._dxgiFormat = DDSFormat::kDXGIFormatR8G8B8A8Unorm;
        const uint32 mip0 = kStreamedTextureExtent * kStreamedTextureExtent * kRGBA8BytesPerPixel;
        image._bytes.assign( mip0 + mip0 / 4u, 0u );
        return image;
    }
} // namespace

/**
 * @brief [Texture2DStableSRVTest] 위쪽 밉을 올려도 SRV 번호가 그대로이고 그 번호가 새 텍스처를 가리킨다(언리얼 `RHIUpdateTextureReference`).
 * @details 변이: `finishStreamIn` 가 새 번호를 등록하면(예전 길) 번호가 바뀌어 첫 단언이 진다. 번호를 다시 묶지 않으면 두 번째 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, PromotionKeepsSRV )
{
    FakeBindlessFactory device;
    const DDSImageData  image = makeStreamedImage();
    Texture2D           texture;
    SW_REQUIRE_TRUE( texture.loadFromImage( &device, "textures/streamed.dds", image, TextureResidency::StreamingBase, 0 ) );
    SW_REQUIRE_FALSE( texture.isFullyResident() );
    const RHITextureSRVIndex srv     = texture.getSRV();
    const RHITextureHandle   lowMips = texture.getHandle();
    // 올리기 줄은 바이트를 쥐지 않고 밉 범위를 다시 읽는다 — 여기서는 그 범위를 이미지에서 잘라 넘긴다.
    const TextureMipLayout layout   = Texture2D::makeMipLayout( image );
    const uint32           firstMip = Texture2D::computeStreamInFirstMip( layout, 0 );
    uint64                 offset{ 0 };
    uint64                 size{ 0 };
    layout.getRange( firstMip, static_cast<uint32>( layout._listMip.size() ) - firstMip, offset, size );
    vector<uint8> mipBytes;
    mipBytes.assign( image._bytes.begin() + static_cast<ptrdiff_t>( offset ), image._bytes.begin() + static_cast<ptrdiff_t>( offset + size ) );
    SW_REQUIRE_TRUE( texture.beginUploadMips( &device, layout, firstMip, mipBytes, 0, AsyncWait::Block ) == Texture2DUploadStep::Submitted );
    SW_EXPECT_EQUAL( static_cast<size_t>( size ), mipBytes.size() ); // 바이트는 부른 쪽에 돌아온다
    RHIBindlessTexture retired{};
    SW_REQUIRE_TRUE( texture.finishStreamIn( &device, AsyncWait::Block, retired ) == AsyncLoadState::Ready );

    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), device.findTexture( srv ) );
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
    FakeBindlessFactory      device;
    const RHITextureHandle   placeholder = RHIDeviceTestAccess::createTextureNative( device, RHITextureDesc{} ); // 로드 중 텍스처
    const RHITextureSRVIndex reserved    = device.reserveBindlessTexture( placeholder );
    SW_REQUIRE_TRUE( reserved != kInvalidDescriptorIndex );
    Texture2D texture;
    texture.attachReservedSRV( reserved, &device );
    SW_EXPECT_EQUAL( reserved, texture.getStableSRV() ); // 올리기 전에도 머티리얼이 쥘 번호가 있다

    SW_REQUIRE_TRUE( texture.createRenderTarget( &device, "rendertarget/stable", kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );
    SW_EXPECT_EQUAL( reserved, texture.getSRV() );
    SW_EXPECT_EQUAL( reserved, texture.getStableSRV() );
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, texture.getKeptSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), device.findTexture( reserved ) );
    texture.releaseRHI( &device );
    SW_EXPECT_TRUE( device.findTexture( reserved ) == nullptr ); // 텍스처를 내리면 번호도 놓는다
}

/**
 * @brief [Texture2DStableSRVTest] 렌더 타깃 크기를 바꿔도 SRV 번호가 그대로이고 그 번호가 새 타깃을 가리킨다(`TextureCache::resizeRenderTarget` 의 길).
 * @details 변이: `detachRHIKeepingSRV` 가 번호를 해제 줄로 보내면(예전 길) 다시 만든 타깃이 새 번호를 받아 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, ResizeKeepsSRV )
{
    FakeBindlessFactory device;
    Texture2D           texture;
    SW_REQUIRE_TRUE( texture.createRenderTarget( &device, "rendertarget/resized", kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );
    const RHITextureSRVIndex srv = texture.getSRV();
    RHIBindlessTexture       retired{};
    texture.detachRHIKeepingSRV( &device, retired );
    SW_EXPECT_EQUAL( srv, texture.getStableSRV() ); // 다시 만드는 동안에도 같은 번호다
    SW_REQUIRE_TRUE( texture.createRenderTarget( &device, "rendertarget/resized", kResizedRenderTargetExtent, kResizedRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );

    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), device.findTexture( srv ) );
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
    FakeBindlessFactory device;
    FakeBindlessFactory newDevice;
    Texture2D           texture;
    texture.setCPUBytes( "cpu/restored", 2u, 2u, vector<uint8>( MathUtil::multiplySize( 2u, 2u, kRGBA8BytesPerPixel ), 255u ) );
    SW_REQUIRE_TRUE( texture.initRHI( &device ) );
    SW_EXPECT_FALSE( texture.isRHIValid() ); // 아무도 빌리지 않았다
    SW_REQUIRE_TRUE( Texture2DTestAccess::loadFromCPUBytes( texture, &device ) );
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
 * @brief [Texture2DStableSRVTest] 파일이 사라진 텍스처는 새 장치에 올리지 않을 뿐 장치 교체를 실패로 만들지 않는다
 * @details 변이: 읽지 못한 것을 `initRHI` 의 실패로 돌리면(예전 길) 지워진 파일 하나 때문에 백엔드 교체가 앱을 끝낸다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, DeviceChangeSurvivesDeletedFile )
{
    constexpr string_view kPath = "engine/test/device_change/deleted.dds";
    if ( engine::EngineScopeUtil::getSubsystem<AssetPaths>().isExcludedForHost( kPath ) == false )
        SW_EXPECT_LOG( "DDS.ReadFailed" ); // 전용 서버는 텍스처를 패키지에서 빼 읽기 오류를 남기지 않는다
    SW_EXPECT_LOG( "Texture.LoadFailed" );
    FakeBindlessFactory device;
    FakeBindlessFactory newDevice;
    Texture2D           texture;
    SW_REQUIRE_TRUE( texture.loadFromImage( &device, kPath, makeStreamedImage(), TextureResidency::Full, 0 ) );

    texture.releaseRHI( &device ); // 장치가 내려간다
    texture.prepareRHI();
    SW_EXPECT_TRUE( texture.initRHI( &newDevice ) );
    SW_EXPECT_FALSE( texture.isRHIValid() );
}

/**
 * @brief [Texture2DStableSRVTest] 올리는 사이 장치가 바뀌면 진행 중이던 로드는 실패하지 않고 새 장치에 다시 낸다
 * @details 변이: 낸 업로드가 없는 것을 실패로 치면(예전 길) 로딩 중 백엔드를 바꾼 장면의 텍스처가 누락 체커로 굳는다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, DeviceChangeResubmitsLoadInFlight )
{
    FakeBindlessFactory device;
    device._finalStatus = AsyncLoadState::Pending; // 옛 장치는 끝내지 못했다
    FakeBindlessFactory   newDevice;
    constexpr string_view kPath = "rendertarget/test_device_change";
    TextureCache          cache;
    cache.linkDevice( &device );
    cache.getRenderTargetDeclarationSink().declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    TextureHandle load = cache.request( kPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    SW_REQUIRE_FALSE( load.isReady() );
    Texture2D* const pTexture = load.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pTexture );
    SW_REQUIRE_TRUE( pTexture->hasUploadInFlight() );

    pTexture->releaseRHI( &device ); // 장치가 내려간다
    cache.linkDevice( &newDevice );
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
    FakeBindlessFactory   device;
    constexpr string_view kPath = "rendertarget/test_color_space";
    TextureCache          cache;
    cache.linkDevice( &device );
    TextureHandle load = cache.request( kPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream ); // 알리기 전에 빌린다(머티리얼이 먼저)
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    Texture2D* const pTexture = load.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pTexture );
    cache.getRenderTargetDeclarationSink().declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    SW_EXPECT_TRUE( pTexture->getRenderTargetColorSpace() == RenderTargetColorSpace::Linear );
    SW_EXPECT_TRUE( Texture2D::isSampledLinear( RHIFormat::R8G8B8A8_UNORM, pTexture->getRenderTargetColorSpace() ) );
    SW_EXPECT_FALSE( Texture2D::isSampledLinear( RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::DisplaySignal ) );

    cache.getRenderTargetDeclarationSink().declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::DisplaySignal );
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
    FakeBindlessFactory   device;
    constexpr string_view kLinear = "rendertarget/test_tag_linear";
    constexpr string_view kSignal = "rendertarget/test_tag_signal";
    constexpr uint32      kIndex  = 7u; // 에뮬 장치의 칸 서수
    TextureCache          cache;
    cache.linkDevice( &device );
    TextureHandle linearLoad = cache.request( kLinear, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    TextureHandle signalLoad = cache.request( kSignal, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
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
    cache.getRenderTargetDeclarationSink().declareRenderTarget( kLinear, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    cache.getRenderTargetDeclarationSink().declareRenderTarget( kSignal, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::DisplaySignal );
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
    FakeBindlessFactory      device;
    const RHITextureHandle   placeholder = RHIDeviceTestAccess::createTextureNative( device, RHITextureDesc{} );
    const RHITextureSRVIndex reserved    = device.reserveBindlessTexture( placeholder );
    SW_REQUIRE_TRUE( reserved != kInvalidDescriptorIndex );
    Texture2D texture;
    texture.attachReservedSRV( reserved, &device );
    device._finalStatus = AsyncLoadState::Failed;

    SW_EXPECT_FALSE( texture.createRenderTarget( &device, "rendertarget/failed", kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) );
    SW_EXPECT_EQUAL( reserved, texture.getKeptSRV() );
    SW_EXPECT_EQUAL( reserved, texture.getStableSRV() );
    SW_EXPECT_EQUAL( 0u, device._unregisterCount );
    texture.releaseRHI( &device ); // 텍스처를 내리면 지키던 번호도 놓는다
    SW_EXPECT_EQUAL( 1u, device._unregisterCount );
}

/**
 * @brief [Texture2DStableSRVTest] 산 번호로 올라간 텍스처에 첫 업로드를 다시 내면 거절하고 번호 · 텍스처를 그대로 둔다(`Texture2DUploadStep::AlreadyResident`)
 * @details 변이: 1단계가 산 번호를 `releaseRHIKeepingSRV` 로 놓던 길로 되돌리면 번호가 등록 해제되어(`_unregisterCount`) 그 번호를 쥔 머티리얼이 해제된 칸을 읽는다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, ReuploadOfResidentTextureKeepsSRV )
{
    FakeBindlessFactory device;
    const DDSImageData  image = makeStreamedImage();
    Texture2D           texture;
    SW_REQUIRE_TRUE( texture.loadFromImage( &device, "textures/resident.dds", image, TextureResidency::Full, 0 ) );
    const RHITextureSRVIndex srv    = texture.getSRV();
    const RHITextureHandle   handle = texture.getHandle();

    SW_EXPECT_TRUE( texture.beginUploadFromImage( &device, "textures/resident.dds", image, TextureResidency::StreamingBase, 0, AsyncWait::Block ) == Texture2DUploadStep::AlreadyResident );
    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( handle, texture.getHandle() );
    SW_EXPECT_EQUAL( handle, device.findTexture( srv ) );
    SW_EXPECT_EQUAL( 0u, device._unregisterCount );
    SW_EXPECT_FALSE( texture.hasUploadInFlight() );
    texture.releaseRHI( &device );
}

/**
 * @brief [Texture2DStableSRVTest] 로드가 끝나기 전에 장치 교체의 `initRHI` 가 텍스처를 먼저 올렸으면, 로드의 완료는 다시 올리지 않고 그 번호로 끝난다
 * @details shooter3dreplay 의 백엔드 교체 단계에서 난 길이다. 머티리얼이 장치 교체 직후 받아 쥔 번호를, 늦게 끝난 로드가 다시 올리며 놓아 `RHI.BindlessIndexDead` 가 났다.
 *          변이: 완료가 산 텍스처에 다시 올리면 번호가 바뀌고 옛 번호가 등록 해제되어 둘째 · 셋째 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, LoadCompletionKeepsSRVUploadedByDeviceChange )
{
    FakeBindlessFactory   device;
    constexpr string_view kPath = "rendertarget/test_device_change_first";
    TextureCache          cache;
    cache.linkDevice( &device );
    cache.getRenderTargetDeclarationSink().declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    TextureHandle    load     = cache.request( kPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    Texture2D* const pTexture = load.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pTexture );
    SW_REQUIRE_TRUE( pTexture->createRenderTarget( &device, kPath, kRenderTargetExtent, kRenderTargetExtent, RHIFormat::R8G8B8A8_UNORM, RenderTargetColorSpace::Linear ) ); // 장치 교체의 `initRHI`
    const RHITextureSRVIndex srv = pTexture->getSRV();
    SW_REQUIRE_TRUE( srv != kInvalidDescriptorIndex );

    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    SW_EXPECT_TRUE( load.isReady() );
    SW_EXPECT_EQUAL( srv, pTexture->getSRV() );
    SW_EXPECT_EQUAL( 0u, device._unregisterCount );
    load.reset();
}

/**
 * @brief [Texture2DStableSRVTest] 밉을 내려도(R6-6) SRV 번호가 그대로이고 그 번호가 작은 새 텍스처를 가리킨다 — 다시 올릴 위쪽 밉 수가 남는다(언리얼 `FTexture2DStreamOut`)
 * @details 변이: 내리기가 새 번호를 등록하면 첫 단언이, `finishStreamIn` 가 위쪽 밉 수를 0 으로 두면 마지막 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, DemotionKeepsSRV )
{
    FakeBindlessFactory device;
    const DDSImageData  image = makeStreamedImage();
    Texture2D           texture;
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
    SW_REQUIRE_TRUE( texture.beginUploadMips( &device, layout, target, mipBytes, 0, AsyncWait::Block ) == Texture2DUploadStep::Submitted );
    RHIBindlessTexture retired{};
    SW_REQUIRE_TRUE( texture.finishStreamIn( &device, AsyncWait::Block, retired ) == AsyncLoadState::Ready );

    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_EQUAL( texture.getHandle(), device.findTexture( srv ) );
    SW_EXPECT_EQUAL( fullMips, retired._handle ); // 큰 텍스처는 해제 줄로 간다
    SW_EXPECT_EQUAL( 1u, texture.getMipCount() );
    SW_EXPECT_EQUAL( target, Texture2DTestAccess::getPendingMipCount( texture ) );
    texture.releaseRHI( &device );
}

/**
 * @brief [Texture2DStableSRVTest] 첫 로드를 꼬리 밉 구간만으로 올리고, 위쪽 밉 구간을 받아 같은 SRV 번호로 다 올린다 — 머리 + 꼬리만 읽어도 결과가 전체 읽기와 같다
 * @details 변이: `beginUploadTail` 이 위쪽 밉 수를 0 으로 두면 올리기 줄이 이 텍스처를 고르지 않아(`isFullyResident`) 첫 단언 묶음이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, FirstLoadReadsTailOnly )
{
    FakeBindlessFactory    device;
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
    SW_REQUIRE_TRUE( texture.beginUploadTail( &device, "textures/tail.dds", layout, tailMip, tailBytes, 0, AsyncWait::Block ) == Texture2DUploadStep::Submitted );
    SW_REQUIRE_TRUE( texture.finishUpload( &device, AsyncWait::Block ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( mipCount - tailMip, texture.getMipCount() );
    SW_EXPECT_EQUAL( tailMip, Texture2DTestAccess::getPendingMipCount( texture ) );
    SW_EXPECT_FALSE( texture.isFullyResident() );
    const RHITextureSRVIndex srv = texture.getSRV();

    vector<uint8> topBytes = copyMipRange( 0, mipCount );
    SW_REQUIRE_TRUE( texture.beginUploadMips( &device, layout, 0, topBytes, 0, AsyncWait::Block ) == Texture2DUploadStep::Submitted );
    RHIBindlessTexture retired{};
    SW_REQUIRE_TRUE( texture.finishStreamIn( &device, AsyncWait::Block, retired ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( srv, texture.getSRV() );
    SW_EXPECT_TRUE( texture.isFullyResident() );
    SW_EXPECT_EQUAL( mipCount, texture.getMipCount() );
    texture.releaseRHI( &device );
}

/**
 * @brief [Texture2DStableSRVTest] CPU 원본 쓰기는 uint32 로 넘치는 구간(`_x + _width` 가 감아 작아지는 값)을 거절하고, 안쪽 구간은 받는다
 * @details 변이: 범위 검사를 덧셈(`_x + _width <= 너비`)으로 되돌리면 첫 쓰기가 검사를 지나 `_cpuBytes` 밖에 쓰고 `Rejected` 단언이 진다(ASan 은 힙 넘침으로 잡는다).
 */
SW_TEST_CASE( Texture2DStableSRVTest, CPUByteWriteRejectsAWrappingRegion )
{
    Texture2D texture;
    texture.setCPUBytes( "cpu/overflow", 2u, 2u, vector<uint8>( MathUtil::multiplySize( 2u, 2u, kRGBA8BytesPerPixel ), 0u ) );
    const vector<uint8>        row( MathUtil::multiplySize( 2u, 1u, kRGBA8BytesPerPixel ), 255u );
    RHITextureRegionUploadDesc desc{};
    desc._pData     = row.data();
    desc._sizeBytes = static_cast<uint32>( row.size() );
    desc._x         = 0xFFFFFFFFu; // 0xFFFFFFFF + 2 는 uint32 로 1 이다
    desc._width     = 2u;
    desc._height    = 1u;
    SW_EXPECT_TRUE( texture.writeCPUBytes( nullptr, desc ) == RHISubmitResult::Rejected );
    desc._x = 0u;
    desc._y = 0xFFFFFFFFu;
    SW_EXPECT_TRUE( texture.writeCPUBytes( nullptr, desc ) == RHISubmitResult::Rejected );
    desc._y = 1u;
    SW_EXPECT_TRUE( texture.writeCPUBytes( nullptr, desc ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( uint8( 255u ), texture.getCPUBytes().back() );
}

/**
 * @brief [Texture2DStableSRVTest] 로드 중 텍스처 번호 예약(장치 호출)은 캐시 잠금 밖에서 하고, 예약한 번호가 완료 뒤에도 그 텍스처의 번호다
 * @details 변이: `request` 가 쓰기 잠금을 쥔 채 `reserveBindlessTexture` 를 부르면 예약 중의 `find` 가 같은 잠금을 다시 잡아 재잠금 검사로 멈춘다(검사 구성). 다른 `mutex` 를 쥐었으면 잠금 깊이가 0 이 아니다.
 *          완료(`markCompleting`)가 예약을 기다리지 않거나 번호를 붙이지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, StandInReservationRunsOutsideTheCacheLock )
{
    // 서버 단위 실행은 임포트 단계 없이 돌아 엔진 자리 텍스처 .dds 가 없다.
    const EngineDefaultAssets& defaults = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    if ( AssetIO::hasAsset( AssetID{ defaults._loadingTexture.get() } ) == false || AssetIO::hasAsset( AssetID{ defaults._missingTexture.get() } ) == false )
        SW_TEST_SKIP( "engine stand-in textures are not imported in this configuration (server unit runs without Import.assets)" );
    FakeBindlessFactory   device;
    constexpr string_view kPath = "rendertarget/test_reserve_outside_lock";
    TextureCache          cache;
    cache.linkDevice( &device );
    cache.ensurePlaceholderTextures();
    const uint32 reserveCountBefore = device._reserveCount;
    device._reserveHeldLockDepth    = 0; // 자리 텍스처 올리기는 `_placeholderMutex` 를 쥔 채 요청한다(이 테스트가 보는 자리가 아니다)

    device._onReserve = [&cache, kPath]()
    { (void)cache.find( kPath ); };
    TextureHandle load = cache.request( kPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    device._onReserve  = nullptr;
    SW_REQUIRE_EQUAL( reserveCountBefore + 1u, device._reserveCount );
    SW_EXPECT_EQUAL( 0u, device._reserveHeldLockDepth );
    Texture2D* const pTexture = load.getOperation()->getTexture();
    SW_REQUIRE_NOT_NULL( pTexture );
    const RHITextureSRVIndex reserved = pTexture->getStableSRV();
    SW_REQUIRE_TRUE( reserved != kInvalidDescriptorIndex );

    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    SW_REQUIRE_TRUE( load.isReady() );
    SW_EXPECT_EQUAL( reserved, pTexture->getSRV() );
    load.reset();
    TextureCacheTestAccess::releasePlaceholderTextures( cache );
    cache.linkDevice( nullptr );
}

/**
 * @brief [Texture2DStableSRVTest] 놓인 채 유예 중인 텍스처의 위쪽 밉 요청은 읽지 않고 버리며, 다시 잡으면 다시 올린다
 * @details 변이: `updateStreaming` 이 참조 수를 보지 않으면 첫 단언(읽기 0)이 지고, 버리면서 `_bDemoted` 를 세우지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, ReleasedTextureDoesNotStreamTopMips )
{
    const EngineDefaultAssets& defaults = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    if ( AssetIO::hasAsset( AssetID{ defaults._loadingTexture.get() } ) == false || AssetIO::hasAsset( AssetID{ defaults._missingTexture.get() } ) == false )
        SW_TEST_SKIP( "engine stand-in textures are not imported in this configuration (server unit runs without Import.assets)" );

    const test::ScopedScratchDomain domain;
    const test::DDSTestFormat       bc1{ 71, 4, 8 };
    uint64                          payloadBytes = 0;
    const vector<uint8>             dds          = bc1.makeDDS( 1024, 1024, 11, payloadBytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "streamed.dds" ), dds ).has_value() );
    const AssetID assetID = test::ScopedScratchDomain::makeID( "streamed.dds" );

    FakeBindlessFactory device;
    TextureCache        cache;
    cache.linkDevice( &device );

    TextureHandle load = cache.request( assetID.str(), TaskExecutionThread::Worker, TextureStreamingGroup::Streamable );
    SW_REQUIRE_NOT_NULL( load.wait().get() );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 4 ) ); // 대기 목록이 쥔 로드 작업을 놓는다
    engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "Texture2DStableSRVTest" ); // 읽기를 마친 워커 태스크도 제 사본을 놓는다
    SW_REQUIRE_EQUAL( size_t( 1 ), cache.captureStreamingQueue()._listWaiting.size() );
    load.reset();

    const TextureStreamingSettings      settings{};
    const TextureCache::StreamingBudget budget{ 256u * 1024u * 1024u, 256u * 1024u * 1024u, 1080, settings };
    (void)cache.updateStreaming( &device, budget, FrameCountLimit::fromCount( 4 ) );
    SW_EXPECT_EQUAL( 0u, cache.captureStreamingQueue()._readingCount );
    SW_EXPECT_EQUAL( size_t( 0 ), cache.captureStreamingQueue()._listWaiting.size() );

    load = cache.request( assetID.str(), TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    (void)cache.updateStreaming( &device, budget, FrameCountLimit::fromCount( 4 ) );
    SW_EXPECT_EQUAL( 1u, cache.captureStreamingQueue()._readingCount );

    // 읽기 · 업로드를 마저 끝낸 뒤 놓는다
    while ( cache.captureStreamingQueue()._readingCount + cache.captureStreamingQueue()._uploadingCount > 0 )
    {
        (void)cache.updateStreaming( &device, budget, FrameCountLimit::fromCount( 4 ) );
    }
    load.reset();
    TextureCacheTestAccess::releasePlaceholderTextures( cache );
    cache.linkDevice( nullptr );
}

/**
 * @brief [Texture2DStableSRVTest] 위쪽 밉을 올리는 도중 다른 요청이 항목을 넣어 캐시 표가 자라도, 올리기는 그 텍스처의 밉 구간을 본다
 * @details 변이: `updateStreaming` 이 밉 구간을 복사하지 않고 표 안의 주소로 넘기면 표가 자라며 비운 자리를 읽는다 — 품질이 버린 밉 하나를 아직 올릴 밉으로 세어 `isFullyResident` 가 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, StreamInSurvivesRequestsThatGrowTheCache )
{
    const EngineDefaultAssets& defaults = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    if ( AssetIO::hasAsset( AssetID{ defaults._loadingTexture.get() } ) == false || AssetIO::hasAsset( AssetID{ defaults._missingTexture.get() } ) == false )
        SW_TEST_SKIP( "engine stand-in textures are not imported in this configuration (server unit runs without Import.assets)" );
    GlobalVariableInfo* const pMipDrop = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_textureMipDrop" );
    SW_REQUIRE_NOT_NULL( pMipDrop );
    const test::ScopedGlobalVariableValue mipDrop{ *pMipDrop, "1" }; // 캐시가 만들어질 때 뜬다

    constexpr uint32                kMipCount = 11;
    const test::ScopedScratchDomain domain;
    const test::DDSTestFormat       bc1{ 71, 4, 8 };
    uint64                          payloadBytes = 0;
    const vector<uint8>             dds          = bc1.makeDDS( 1024, 1024, kMipCount, payloadBytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "streamed.dds" ), dds ).has_value() );

    FakeBindlessFactory device;
    TextureCache        cache;
    cache.linkDevice( &device );
    TextureHandle          load     = cache.request( test::ScopedScratchDomain::makeID( "streamed.dds" ).str(), TaskExecutionThread::Worker, TextureStreamingGroup::Streamable );
    const Texture2D* const pTexture = load.wait().get(); // `load` 가 쥔다 — 여기서 함께 쥐면 캐시가 장치를 놓을 때 GPU 텍스처가 남는다
    SW_REQUIRE_NOT_NULL( pTexture );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 4 ) );
    SW_REQUIRE_FALSE( pTexture->isFullyResident() );

    const TextureStreamingSettings      settings{};
    const TextureCache::StreamingBudget budget{ 256u * 1024u * 1024u, 256u * 1024u * 1024u, 1080, settings };
    (void)cache.updateStreaming( &device, budget, FrameCountLimit::fromCount( 4 ) );
    SW_REQUIRE_EQUAL( 1u, cache.captureStreamingQueue()._readingCount );

    constexpr uint32      kOtherCount = 256; // 표를 여러 번 다시 잡을 만큼
    vector<TextureHandle> listOther;
    device._onNextTextureCreate = [&cache, &listOther]()
    {
        for ( uint32 index = 0; index < kOtherCount; ++index )
        {
            fixed_string<constant::buffer::kMax64> otherID;
            formatstring( otherID, "rendertarget/test_grow_%#", index );
            listOther.push_back( cache.request( otherID.toString(), TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream ) );
        }
    };
    while ( cache.captureStreamingQueue()._readingCount + cache.captureStreamingQueue()._uploadingCount > 0 )
    {
        (void)cache.updateStreaming( &device, budget, FrameCountLimit::fromCount( 4 ) );
    }
    SW_REQUIRE_EQUAL( size_t( kOtherCount ), listOther.size() );
    SW_EXPECT_EQUAL( kMipCount - 1u, pTexture->getMipCount() );
    SW_EXPECT_TRUE( pTexture->isFullyResident() );

    (void)cache.flushPendingLoads( &device );
    listOther.clear();
    load.reset();
    TextureCacheTestAccess::releasePlaceholderTextures( cache );
    cache.linkDevice( nullptr );
}

/**
 * @brief [Texture2DStableSRVTest] 구간 갱신이 `Busy` 로 막히면 그것과 뒤의 것을 다음 프레임에 맡긴 순서대로 내고, 그사이 새로 맡긴 것은 그 뒤에 낸다
 * @details 변이: `Busy` 뒤의 나머지를 미루지 않거나 미룬 것을 새것 뒤에 두면 순서가 바뀌어(같은 자리를 옛 내용이 덮는다) 마지막 단언이 진다.
 */
SW_TEST_CASE( Texture2DStableSRVTest, BusyRegionUpdatesKeepRequestOrder )
{
    FakeBindlessFactory   device;
    constexpr string_view kPath = "rendertarget/test_region_order";
    TextureCache          cache;
    cache.linkDevice( &device );
    cache.getRenderTargetDeclarationSink().declareRenderTarget( kPath, kRenderTargetExtent, kRenderTargetExtent, RenderTargetColorSpace::Linear );
    TextureHandle load = cache.request( kPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    (void)cache.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) );
    SW_REQUIRE_TRUE( load.isReady() );

    const auto requestAt = [&cache, kPath]( uint32 x )
    { cache.requestRegionUpdate( kPath, x, 0u, 1u, 1u, vector<uint8>( kRGBA8BytesPerPixel, 255u ) ); };
    SW_EXPECT_EQUAL( 0u, cache.flushRegionUpdates( &device ) ); // 맡긴 것이 없다
    for ( uint32 x = 0; x < 3u; ++x )
    {
        requestAt( x );
    }
    device._regionRoom = 1;
    SW_EXPECT_EQUAL( 1u, cache.flushRegionUpdates( &device ) ); // 1 에서 막혀 1 · 2 를 미룬다
    requestAt( 3u );
    device._regionRoom = 8;
    SW_EXPECT_EQUAL( 3u, cache.flushRegionUpdates( &device ) );
    SW_EXPECT_EQUAL( 0u, cache.flushRegionUpdates( &device ) ); // 남은 것이 없다
    SW_EXPECT_TRUE( device._listRegionX == ( vector<uint32>{ 0u, 1u, 2u, 3u } ) );
    load.reset();
    cache.linkDevice( nullptr );
}

SW_TEST_FILE_END()
