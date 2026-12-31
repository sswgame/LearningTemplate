/**
 * @file TestRHIResourceFront.cpp
 * @brief 자원 생성 · bindless 등록의 공통 입구(`IRHIDevice`)가 백엔드에 닿기 전에 거절하는 것입니다(nogpu). 다섯 백엔드가 이 입구 하나를 지난다.
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/IRHIDeviceTestAccess.h"

SW_TEST_FILE_BEGIN( TestRHIResourceFront )

using namespace sw;

namespace
{
    constexpr RHITextureHandle kTexture{ 7 };
    constexpr RHIBufferHandle  kPage{ 9 };
    constexpr uint32           kPageBytes = 1024;

    RHITextureDesc makeDesc( uint32 width, uint32 height, uint32 mipLevels )
    {
        RHITextureDesc desc{};
        desc._width     = width;
        desc._height    = height;
        desc._mipLevels = mipLevels;
        return desc;
    }

    /** @brief 백엔드 몸통에 닿을 때마다 이 스레드의 할당 태그를 적는 가짜 백엔드입니다. 실제 백엔드처럼 태그를 스스로 열지 않는다. */
    class RecordingMemoryTagDevice final : public test::FakeRHIDevice
    {
    public:
        vector<MemoryTag> _listNativeTag; /**< 생성 · 이름 · 등록 · 전송 · 등록 해제 · 자원 해제 몸통에 닿은 호출마다의 태그(닿은 순서) */

    protected:
        void setTextureDebugNameNative( RHITextureHandle, const utf8* ) override { _listNativeTag.push_back( Memory::getCurrentMemoryTag() ); }
        bool pollTextureTransferReadyNative() override
        {
            _listNativeTag.push_back( Memory::getCurrentMemoryTag() );
            return true;
        }
        RHIBufferHandle createBufferNative( const RHIBufferDesc& desc ) override
        {
            _listNativeTag.push_back( Memory::getCurrentMemoryTag() );
            return FakeRHIDevice::createBufferNative( desc );
        }
        RHITextureHandle createTextureNative( const RHITextureDesc& desc ) override
        {
            _listNativeTag.push_back( Memory::getCurrentMemoryTag() );
            return FakeRHIDevice::createTextureNative( desc );
        }
        RHITextureSRVIndex registerBindlessTextureNative( RHITextureHandle texture ) override
        {
            _listNativeTag.push_back( Memory::getCurrentMemoryTag() );
            return FakeRHIDevice::registerBindlessTextureNative( texture );
        }
        bool unregisterBindlessTextureNative( RHITextureSRVIndex index ) override
        {
            _listNativeTag.push_back( Memory::getCurrentMemoryTag() );
            return FakeRHIDevice::unregisterBindlessTextureNative( index );
        }
        bool destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) override
        {
            _listNativeTag.push_back( Memory::getCurrentMemoryTag() );
            return FakeRHIDevice::destroyTextureNative( texture, outReleased );
        }
    };
} // namespace

/**
 * @brief [RHIResourceFrontTest] 텍스처 모양: 크기 0 · 밉 0 · 체인보다 긴 밉 · 맞지 않는 면 수는 서술이 틀렸다
 * @details 변이: 밉 0 을 받으면 D3D11 은 전체 체인, 나머지는 밉 하나를 만든다 — 둘째 단언이 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, TextureShapeNamesOneMeaningForEveryBackend )
{
    SW_EXPECT_TRUE( makeDesc( 64, 16, 7 ).isShapeValid() );
    SW_EXPECT_FALSE( makeDesc( 64, 16, 0 ).isShapeValid() );
    SW_EXPECT_FALSE( makeDesc( 64, 16, 8 ).isShapeValid() );
    SW_EXPECT_FALSE( makeDesc( 0, 16, 1 ).isShapeValid() );
    RHITextureDesc sliced = makeDesc( 64, 64, 1 );
    sliced._arraySize     = 2;
    SW_EXPECT_FALSE( sliced.isShapeValid() );
    sliced._dimension = RHITextureDimension::Texture2DArray;
    SW_EXPECT_TRUE( sliced.isShapeValid() );
}

/**
 * @brief [RHIResourceFrontTest] 샘플 수는 1 아니면 4 이고, 4 는 밉 하나 · 면 하나의 첨부로만 만든다(셰이더 읽기 · UAV 없음)
 * @details WebGPU 의 규칙이다. 변이: 셰이더 읽기 검사를 지우면 D3D · Vulkan 은 만들고 WebGPU 만 거절한다 — 그 단언이 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, MultisampleTextureIsAnAttachmentOnly )
{
    RHITextureDesc color   = makeDesc( 64, 64, 1 );
    color._bIsRenderTarget = SW_TRUE;
    color._sampleCount     = kMultisampleCount;
    color._bIsShaderResource = SW_FALSE;
    SW_EXPECT_TRUE( color.isShapeValid() );

    RHITextureDesc sampled     = color;
    sampled._bIsShaderResource = SW_TRUE;
    SW_EXPECT_FALSE( sampled.isShapeValid() );
    RHITextureDesc unordered      = color;
    unordered._bIsUnorderedAccess = SW_TRUE;
    SW_EXPECT_FALSE( unordered.isShapeValid() );
    RHITextureDesc mipped = color;
    mipped._mipLevels     = 2;
    SW_EXPECT_FALSE( mipped.isShapeValid() );
    RHITextureDesc notAttachment   = color;
    notAttachment._bIsRenderTarget = SW_FALSE;
    SW_EXPECT_FALSE( notAttachment.isShapeValid() );
    RHITextureDesc two = color;
    two._sampleCount   = 2;
    SW_EXPECT_FALSE( two.isShapeValid() );
}

/**
 * @brief [RHIResourceFrontTest] 틀린 모양 · 빈 크기 · 내용 없는 정점 버퍼는 백엔드에 닿지 않고 같은 로그 ID 로 거절된다
 * @details 변이: 입구의 검사를 지우면 가짜 백엔드가 핸들을 내 유효 단언이 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, InvalidCreationNeverReachesTheBackend )
{
    SW_EXPECT_LOG( "RHI.TextureShapeInvalid" );
    SW_EXPECT_LOG( "RHI.BufferSizeZero" );
    SW_EXPECT_LOG( "RHI.BufferContentMissing" );
    test::FakeRHIDevice device;
    device._nextTexture = 1;

    RHITextureSlot slot;
    SW_EXPECT_TRUE( slot.ensure( device, makeDesc( 8, 8, 0 ), "Slot" ) == RHITextureEnsureResult::Failed );
    SW_EXPECT_EQUAL( uint64( 1 ), device._nextTexture );

    const uint32      value{ 1 };
    RHIGeometryBuffer geometry;
    SW_EXPECT_FALSE( geometry.createVertex( device, nullptr, sizeof( value ) ) );
    SW_EXPECT_FALSE( geometry.createIndex( device, &value, 0 ) );
    SW_EXPECT_FALSE( geometry.createGPUVertex( device, 0 ) );
    SW_EXPECT_FALSE( geometry.createGPUIndex( device, 0 ) );
    SW_EXPECT_TRUE( device._uniqueLiveBuffer.empty() );
    SW_EXPECT_TRUE( geometry.createVertex( device, &value, sizeof( value ) ) );
    geometry.release( &device );
}

/**
 * @brief [RHIResourceFrontTest] 16비트 인덱스 셋(6 바이트)의 인덱스 버퍼는 백엔드에 8 바이트로 닿고, 늘린 끝 두 바이트는 0 이다
 * @details 변이: 입구가 크기를 올리지 않으면 DX12 첫 내용 복사가 정렬 검사(RHI.BufferRegionUnaligned)에 걸려 버퍼가 빈 채로 남는다. 크기 단언이 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, IndexBufferSizeIsRoundedUpToTheCopyAlignment )
{
    test::FakeRHIDevice device;

    const uint16      arrIndex[3]{ 0x0102, 0x0304, 0x0506 };
    RHIGeometryBuffer geometry;
    SW_EXPECT_TRUE( geometry.createIndex( device, arrIndex, sizeof( arrIndex ) ) );
    SW_EXPECT_EQUAL( size_t( 8 ), device._lastIndexContent.size() );
    SW_EXPECT_TRUE( Memory::compare( device._lastIndexContent.data(), arrIndex, sizeof( arrIndex ) ) == 0 );
    SW_EXPECT_EQUAL( uint8( 0 ), device._lastIndexContent[6] );
    SW_EXPECT_EQUAL( uint8( 0 ), device._lastIndexContent[7] );
    geometry.release( &device );
}

/**
 * @brief [RHIResourceFrontTest] 등록할 수 없는 텍스처(모르는 핸들 · 배열 · SRV 없음 · 첫 업로드 중 · UAV 없음)는 등록 · 다시 묶기 · 활성화가 모두 같은 로그 ID 로 거절한다
 * @details 변이: 검사 하나를 지우면 가짜 백엔드가 번호를 내 무효 단언이 진다(WebGPU 는 형태 검사가 없었고 DX11 · GL · Vulkan 은 UAV 검사가 저마다 달랐다).
 */
SW_TEST_CASE( RHIResourceFrontTest, UnregistrableTextureIsRejectedTheSameWay )
{
    SW_EXPECT_LOG( "RHI.BindlessTextureUnknown" );
    SW_EXPECT_LOG( "RHI.BindlessTextureNotTexture2D" );
    SW_EXPECT_LOG( "RHI.BindlessTextureNotShaderResource" );
    SW_EXPECT_LOG( "RHI.RegisterBeforeTransferDone" );
    SW_EXPECT_LOG( "RHI.BindlessTextureNotUnorderedAccess" );
    test::FakeRHIDevice factory;
    SW_EXPECT_TRUE( factory.registerBindlessTexture( kTexture ) != kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.isTextureReadyToSample( kTexture ) );
    SW_EXPECT_TRUE( factory.registerBindlessTexture( RHITextureHandle{ 0 } ) == kInvalidDescriptorIndex );

    factory._textureInfo._dimension = RHITextureDimension::TextureCube;
    SW_EXPECT_TRUE( factory.registerBindlessTexture( kTexture ) == kInvalidDescriptorIndex );
    SW_EXPECT_FALSE( factory.rebindBindlessTexture( RHITextureSRVIndex{ 1 }, kTexture ) );
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::activateReservedBindlessTexture( factory, RHITextureSRVIndex{ 1 }, kTexture ) );
    factory._textureInfo._dimension = RHITextureDimension::Texture2D;

    factory._textureInfo._bShaderResource = SW_FALSE;
    SW_EXPECT_TRUE( factory.registerBindlessTexture( kTexture ) == kInvalidDescriptorIndex );
    factory._textureInfo._bShaderResource = SW_TRUE;

    factory._textureInfo._bFirstUploadComplete = SW_FALSE;
    SW_EXPECT_TRUE( factory.registerBindlessTexture( kTexture ) == kInvalidDescriptorIndex );
    SW_EXPECT_FALSE( factory.isTextureReadyToSample( kTexture ) );
    factory._textureInfo._bFirstUploadComplete = SW_TRUE;

    factory._textureInfo._bUnorderedAccess = SW_FALSE;
    SW_EXPECT_TRUE( factory.registerBindlessTextureUAV( kTexture ) == kInvalidDescriptorIndex );
}

/**
 * @brief [RHIResourceFrontTest] 텍스처 형식은 백엔드 서술(`describeTextureNative`) 하나에서 나오고, 백버퍼 · 모르는 핸들은 서술이 없다
 * @details 변이: `getTextureFormat` 을 다시 백엔드 가상으로 두면 가짜가 Unknown 을 내 첫 단언이 진다. 백버퍼 거름을 지우면 가짜가 산 텍스처로 답해 둘째가 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, TextureInfoComesFromOneBackendDescription )
{
    test::FakeRHIDevice factory;
    SW_EXPECT_TRUE( factory.getTextureFormat( kTexture ) == RHIFormat::R8G8B8A8_UNORM );
    RHITextureInfo info{};
    SW_EXPECT_FALSE( factory.describeTexture( kRHIBackBufferTexture, info ) );
    SW_EXPECT_TRUE( factory.getTextureFormat( RHITextureHandle{ 0 } ) == RHIFormat::Unknown );
    SW_EXPECT_TRUE( factory.describeTexture( kTexture, info ) );
    SW_EXPECT_EQUAL( 64u, info._width );
    SW_EXPECT_TRUE( info._bRenderTarget != SW_FALSE );
}

/**
 * @brief [RHIResourceFrontTest] 상수 버퍼 구간은 256 B 배수에서 시작하고 페이지 안이어야 한다 — 다섯 백엔드가 같은 규칙이다
 * @details 예전에는 DX11 이 끝을 보지 않았고 GL 은 장치의 정렬만 봤다. 변이: 끝 검사를 지우면 넘는 구간 단언이 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, ConstantSliceMustLieInsideThePage )
{
    SW_EXPECT_LOG( "RHI.BadConstantBufferSlice" );
    test::FakeRHIDevice factory;
    factory._bufferAccessBytes = kPageBytes;
    factory.recordBufferType( kPage, RHIBufferType::Structured );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 0, 256 } ) == kInvalidDescriptorIndex ); // 상수 버퍼가 아니면 페이지가 아니다
    factory.recordBufferType( kPage, RHIBufferType::Constant );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 256, 768 } ) != kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 128, 256 } ) == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 512, 768 } ) == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 0, 0 } ) == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 0xFFFFFF00u, 512 } ) == kInvalidDescriptorIndex ); // 더하기가 32비트를 넘는다
}

/**
 * @brief [RHIResourceFrontTest] 장치 한도(`RHIDeviceLimits`)를 넘는 구조 버퍼 · 상수 버퍼 · 상수 구간 · 텍스처는 백엔드에 닿지 않고 거절되고, 한도와 같은 요청은 지난다
 * @details 장치가 기동 능력으로 묶은 한도를 쓴다. 변이: 입구의 한도 검사 하나를 지우면 가짜 백엔드가 만든 수 · 핸들을 내 그 단언이 진다.
 */
SW_TEST_CASE( RHIResourceFrontTest, CreationOverDeviceLimitIsRejected )
{
    SW_EXPECT_LOG( "RHI.BufferOverDeviceLimit" );
    SW_EXPECT_LOG( "RHI.TextureOverDeviceLimit" );
    SW_EXPECT_LOG( "RHIStructuredBuffer.FailedCreateStructuredBuffer" );
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    RHICapabilities capabilities{};
    capabilities._limits._maxConstantBufferBytes = kPageBytes;
    capabilities._limits._maxStorageBufferBytes  = 4096;
    capabilities._limits._maxTextureDimension2D  = 64;
    capabilities._limits._maxTextureArrayLayers  = 4;
    device.bindResourceFront( RHIBackend{}, capabilities );

    const RHIBufferUsage usage = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource;
    RHIStructuredBuffer  fits;
    SW_EXPECT_TRUE( fits.ensureCapacity( &device, 16, 256, usage, false, false, nullptr ) ); // 한도와 같다
    RHIStructuredBuffer over;
    SW_EXPECT_FALSE( over.ensureCapacity( &device, 16, 257, usage, false, false, nullptr ) );
    SW_EXPECT_EQUAL( 1u, device._structuredCreateCount );

    RHIConstantBuffer constant;
    SW_EXPECT_FALSE( constant.create( &device, kPageBytes + 256 ) );
    SW_EXPECT_TRUE( constant.create( &device, kPageBytes ) ); // 한도와 같다
    constant.release( &device );

    device._bufferAccessBytes = static_cast<uint64>( kPageBytes ) * 2;
    device.recordBufferType( kPage, RHIBufferType::Constant );
    SW_EXPECT_TRUE( device.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 0, kPageBytes } ) != kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( device.registerBindlessBufferSRV( RHIBufferSlice{ kPage, 0, kPageBytes + 256 } ) == kInvalidDescriptorIndex );

    RHITextureSlot slot;
    SW_EXPECT_TRUE( slot.ensure( device, makeDesc( 128, 16, 1 ), "OverLimit" ) == RHITextureEnsureResult::Failed );
    SW_EXPECT_EQUAL( uint64( 1 ), device._nextTexture );
    SW_EXPECT_TRUE( slot.ensure( device, makeDesc( 64, 64, 1 ), "AtLimit" ) != RHITextureEnsureResult::Failed );
    SW_EXPECT_EQUAL( uint64( 2 ), device._nextTexture );

    fits.release( &device );
    slot.release( &device );
}

/**
 * @brief [RHIResourceFrontTest] 프레임 칸 수만큼 잇댄 상수 버퍼 링이 32 비트를 넘으면 장치 한도가 4 GB 여도 백엔드에 닿지 않는다
 * @details 변이: 입구의 링 검사를 지우면 가짜 백엔드가 핸들을 내 거절 단언이 진다(Vulkan 은 32 비트 곱이 감겨 작은 버퍼를 성공으로 만들었다).
 */
SW_TEST_CASE( RHIResourceFrontTest, ConstantRingOver32BitsIsRejected )
{
    SW_EXPECT_LOG( "RHI.BufferSizeOverflow" );
    test::FakeRHIDevice device;
    RHICapabilities     capabilities{};
    capabilities._limits._maxConstantBufferBytes = 0xFFFFFFFFu; // AMD 장치의 maxUniformBufferRange
    device.bindResourceFront( RHIBackend{}, capabilities );

    RHIConstantBuffer over;
    SW_EXPECT_FALSE( over.create( &device, 0x60000000u ) ); // 256 B 배수 × 3 칸 = 0x1_2000_0000
    SW_EXPECT_TRUE( device._listLiveConstantBuffer.empty() );
    RHIConstantBuffer fits; // 가짜는 바이트를 실제로 잡으므로 작은 크기로 지나는 쪽만 본다
    SW_EXPECT_TRUE( fits.create( &device, kPageBytes ) );
    fits.release( &device );
}

/** @brief [RHIResourceFrontTest] 산 번호가 아닌 것의 해제는 어느 백엔드에서든 알린다 — 예전에는 DX11 · GL · WebGPU 가 조용히 지나갔다 */
SW_TEST_CASE( RHIResourceFrontTest, ReleasingAnIndexTwiceIsReported )
{
    SW_EXPECT_LOG( "RHI.BindlessIndexNotOwned" );
    test::FakeRHIDevice factory;
    factory.unregisterBindlessResource( RHIBufferSRVIndex{ 3 } );
    factory._releasedIndex = RHIBufferSRVIndex{ 3 };
    factory.unregisterBindlessResource( RHIBufferSRVIndex{ 3 } );
}

/**
 * @brief [RHIResourceFrontTest] 생성 · 등록 · 전송 · 해제 입구가 부른 백엔드 몸통은 부른 쪽 태그가 아니라 장치 태그 아래에서 돌고, 입구를 나오면 부른 쪽 태그로 돌아온다
 * @details 백엔드는 태그를 열지 않는다. 생성은 열쇠가, 등록 · 등록 해제는 입구의 검사가, 이름 · 전송 · 자원 해제는 입구 몸통이 연다(`ScopedRHIDeviceMemoryTag`). 가짜 상수 버퍼는 CPU 메모리를 잡으므로 바이트로도 본다.
 *          변이: 열쇠의 범위 멤버를 지우면 생성 두 줄의 태그가 Game 이 되고 상수 버퍼 바이트가 Game 줄에 남는다. `requireRegistryMutable` 이 범위를 돌려주지 않으면 등록 · 해제 줄이 Game 이 된다.
 */
SW_TEST_CASE( RHIResourceFrontTest, BackendRunsUnderTheDeviceMemoryTag )
{
    RecordingMemoryTagDevice device;
    device._textureReadbackResult = RHISubmitResult::Accepted;
    RHIConstantBuffer constant;
    RHITextureSlot    slot;
    RHITextureMipSpan layout{};
    RHITextureDesc    sampled  = makeDesc( 8, 8, 1 );
    sampled._bIsShaderResource = SW_TRUE;

    const ScopedMemoryTag callerScope{ MemoryTag::Game };
    const int64           gameBytes    = Memory::getThreadLiveBytes( MemoryTag::Game );
    const int64           deviceBytes  = Memory::getThreadLiveBytes( ScopedRHIDeviceMemoryTag::kMemoryTag );
    const bool            bConstant    = constant.create( &device, kPageBytes );                                     // 버퍼 생성
    const bool            bSlot        = slot.ensure( device, sampled, "Probe" ) == RHITextureEnsureResult::Created; // 텍스처 생성 → 이름 → SRV 등록
    const bool            bReadback    = device.submitTextureReadback( slot._texture, 0, 0, layout ).isAccepted();   // 전송
    const int64           gameGrowth   = Memory::getThreadLiveBytes( MemoryTag::Game ) - gameBytes;
    const int64           deviceGrowth = Memory::getThreadLiveBytes( ScopedRHIDeviceMemoryTag::kMemoryTag ) - deviceBytes;
    const MemoryTag       callerTag    = Memory::getCurrentMemoryTag();
    slot.release( &device ); // SRV 해제 → 텍스처 해제
    constant.release( &device );

    SW_EXPECT_TRUE( bConstant );
    SW_EXPECT_TRUE( bSlot );
    SW_EXPECT_TRUE( bReadback );
    if constexpr ( kMemoryTagScopesEnabled )
    {
        SW_EXPECT_EQUAL( size_t( 7 ), device._listNativeTag.size() ); // 버퍼 생성 · 텍스처 생성 · 이름 · SRV 등록 · 전송 · SRV 해제 · 텍스처 해제
        for ( const MemoryTag nativeTag : device._listNativeTag )
        {
            SW_EXPECT_TRUE( nativeTag == ScopedRHIDeviceMemoryTag::kMemoryTag );
        }
        SW_EXPECT_TRUE( callerTag == MemoryTag::Game );
        SW_EXPECT_TRUE( deviceGrowth >= static_cast<int64>( kPageBytes ) );
        SW_EXPECT_EQUAL( int64( 0 ), gameGrowth );
    }
}

SW_TEST_FILE_END()
