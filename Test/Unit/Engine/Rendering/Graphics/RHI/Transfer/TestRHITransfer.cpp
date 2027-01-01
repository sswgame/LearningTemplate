/**
 * @file TestRHITransfer.cpp
 * @brief 비동기 전송 계약(`RHI/Transfer`) 테스트 — 티켓 · 제출 결과의 모양, 장치 세대, 폴링 · 재시도 대기, 시리얼 발급기, 펜스 줄, 읽기 보관표, 동기 변형, 영역 업로드 검사입니다.
 * @details 실제 백엔드의 전송은 시나리오가 본다. 여기서는 전송 계약만 흉내 내는 팩토리(`FakeTransferFactory`)로 대기 · 짝 맞추기를 본다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureUpload.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITextureTransferUtil.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferUtil.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRHITransfer )

using namespace sw;

namespace
{
    /** @struct PendingReadbackTestAccess @brief `RHITransferUtil::PendingReadback` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PendingReadbackTestAccess
    {
        static constexpr const utf8* kIsValid = "isValid";

        static bool isValid( const RHITransferUtil::PendingReadback& self ) { return test::ReflectedMethod<bool()>::call( self, kIsValid ); }
    };

    constexpr uint32 kFakeDeviceGeneration = 7;
    constexpr uint32 kFakeTextureExtent    = 4;
    constexpr uint32 kFakeTextureBytes     = kFakeTextureExtent * kFakeTextureExtent * 4;

    /** @brief 가짜 텍스처 전체를 덮는 업로드입니다(@p pTexels 는 `kFakeTextureBytes` 바이트). */
    RHITextureUploadDesc makeFakeUpload( const uint8* pTexels )
    {
        RHITextureUploadDesc desc{};
        desc._pData     = pTexels;
        desc._sizeBytes = kFakeTextureBytes;
        return desc;
    }

    /**
     * @brief 전송 계약만 흉내 내는 팩토리입니다. 나머지 가상 함수는 쓰이지 않는다(호출되면 0 · false 를 돌려준다).
     * @details 제출은 `_busyCountBeforeAccept` 번 `Busy` 를 돌려준 뒤 받아들이고, 폴링은 `_pendingCountBeforeFinal` 번 `Pending` 을 돌려준 뒤 `_finalStatus` 를 준다.
     *          읽기 결과를 가져가거나 버린 횟수를 세어 `RHITransferUtil` 이 짝을 맞추는지 본다. 인터페이스의 순수 가상을 모두 구현하므로 인터페이스가 바뀌면 컴파일이 깨진다.
     */
    class FakeTransferFactory final : public test::FakeRHIDevice
    {
    public:
        uint32         _busyCountBeforeAccept{ 0 };
        uint32         _pendingCountBeforeFinal{ 0 };
        AsyncLoadState _finalStatus{ AsyncLoadState::Ready };
        uint8          _bRejectSubmit : 1;
        uint32         _submitCount{ 0 };
        uint32         _pollCount{ 0 };
        uint32         _takeCount{ 0 };
        uint32         _discardCount{ 0 };

        FakeTransferFactory()
            : _bRejectSubmit{ SW_FALSE }
        {
        }
        RHITransferSubmit submit()
        {
            ++_submitCount;
            if ( _bRejectSubmit )
                return RHITransferSubmit::makeRejected();
            if ( _submitCount <= _busyCountBeforeAccept )
                return RHITransferSubmit::makeBusy();
            return RHITransferSubmit::makeAccepted( _submitCount, kFakeDeviceGeneration );
        }

        // 기반에서 공개인 전송 훅
        AsyncLoadState pollTransfer( RHITransferTicket ) override
        {
            ++_pollCount;
            return _pollCount <= _pendingCountBeforeFinal ? AsyncLoadState::Pending : _finalStatus;
        }
        bool takeTextureReadback( RHITransferTicket, vector<uint8>& outBytes ) override
        {
            ++_takeCount;
            outBytes.assign( 4, 7 );
            return true;
        }
        void discardTextureReadback( RHITransferTicket ) override { ++_discardCount; }

    protected: // 나머지 훅은 기반처럼 보호 구역이다(테스트는 `RHIDeviceTestAccess` 로 부른다)
        bool                   pollTextureTransferReadyNative() override { return true; }
        RHITransferSubmit      submitTextureUploadNative( const RHICheckedTextureUpload& ) override { return submit(); }
        RHITransferSubmit      submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& ) override { return submit(); }
        RHITransferSubmit      submitTextureReadbackNative( const RHICheckedTextureReadback& ) override { return submit(); }
        RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc&, const RHICompiledGraphicsStages& ) override { return nullptr; }
        RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage&, string_view ) override { return nullptr; }
        RHIBufferHandle        createBufferNative( const RHIBufferDesc& ) override { return nullptr; }
        uint64                 findBufferAccessBytesNative( RHIBufferHandle ) const override { return 0; }
        void                   writeConstantBufferSliceNative( const RHICheckedBufferWrite& ) override {}
        RHISubmitResult        updateBufferRegionsNative( const RHICheckedBufferRegions& ) override { return RHISubmitResult::Accepted; }
        [[nodiscard]] bool     readReadbackBufferNative( RHIBufferHandle, uint32, void* ) override { return false; }
        RHITextureHandle       createTextureNative( const RHITextureDesc& ) override { return nullptr; }
        RHITextureSRVIndex     registerBindlessTextureNative( RHITextureHandle ) override { return kInvalidDescriptorIndex; }
        bool                   rebindBindlessTextureNative( RHITextureSRVIndex, RHITextureHandle ) override { return false; }
        RHITextureSRVIndex     reserveBindlessTextureIndexNative() override { return kInvalidDescriptorIndex; }
        bool                   activateReservedBindlessTextureNative( RHITextureSRVIndex, RHITextureHandle ) override { return false; }
        uint64                 findAllocationBytesNative( RHIBufferHandle ) const override { return 0; }
        uint64                 findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& ) const override { return 0; }
        bool                   describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override
        {
            // 공용 입구가 업로드 · 되읽기를 검사하므로 산 텍스처의 모양이 있어야 한다(`kFakeTextureExtent` 정사각 RGBA8, 밉 · 면 하나).
            outInfo._format               = RHIFormat::R8G8B8A8_UNORM;
            outInfo._width                = kFakeTextureExtent;
            outInfo._height               = kFakeTextureExtent;
            outInfo._mipLevels            = 1;
            outInfo._arraySize            = 1;
            outInfo._bShaderResource      = SW_TRUE;
            outInfo._bUnorderedAccess     = SW_TRUE;
            outInfo._bFirstUploadComplete = SW_TRUE;
            return texture != nullptr;
        }
        bool                    unregisterBindlessTextureNative( RHITextureSRVIndex ) override { return true; }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& ) override { return kInvalidDescriptorIndex; }
        bool                    unregisterBindlessResourceNative( RHIBufferSRVIndex ) override { return true; }
        RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
        RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle ) override { return kInvalidDescriptorIndex; }
        bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex ) override { return true; }

        [[nodiscard]] bool destroyBufferNative( RHIBufferHandle, RHIReleasedResource& ) override { return true; }
        [[nodiscard]] bool destroyTextureNative( RHITextureHandle, RHIReleasedResource& ) override { return true; }
        [[nodiscard]] bool destroyPipelineStateNative( RHIPipelineStateHandle, RHIReleasedResource& ) override { return true; }
    };
} // namespace

/**
 * @brief [RHITextureRegionUploadTest] 영역 업로드 검사 하나가 네 백엔드의 규칙이다 — 행 바이트 · 밉 크기 · 범위 · 포맷 · 데이터 크기
 * @details 64×32 R8 텍스처(밉 2 — 밉 1 은 32×16) · 면 2 로 분기마다 하나씩. 더하기가 넘치는 x + width 도 밖으로 본다.
 */
SW_TEST_CASE( RHITextureRegionUploadTest, ValidationAcceptsInsideAndRejectsTheRest )
{
    SW_EXPECT_LOG( "RHI.RegionUploadRejected" );
    uint8                      arrByte[16 * 8 * 4]{};
    RHITextureRegionUploadDesc good{};
    good._pData      = arrByte;
    good._sizeBytes  = 16 * 8;
    good._x          = 16;
    good._y          = 8;
    good._width      = 16;
    good._height     = 8;
    good._mip        = 1;
    good._arraySlice = 1;

    RHITextureInfo info{};
    info._width      = 64;
    info._height     = 32;
    info._mipLevels  = 2;
    info._arraySize  = 2;
    info._dimension  = RHITextureDimension::Texture2DArray;
    const auto check = [&info]( RHIFormat format, const RHITextureRegionUploadDesc& desc )
    {
        info._format = format;
        return RHICheckedTextureRegionUpload::check( RHITextureHandle{ 1 }, &info, desc, "test" );
    };

    SW_EXPECT_EQUAL( 16u, check( RHIFormat::R8_UNORM, good ).getRowBytes() );
    RHITextureRegionUploadDesc rgba = good;
    rgba._sizeBytes                 = 16 * 8 * 4;
    SW_EXPECT_EQUAL( 64u, check( RHIFormat::R8G8B8A8_UNORM, rgba ).getRowBytes() );
    SW_EXPECT_EQUAL( 16u * 8u * 4u, check( RHIFormat::R8G8B8A8_UNORM, rgba ).getSizeBytes() );

    RHITextureRegionUploadDesc bad = good;
    bad._x                         = 17; // 밉 1 은 32 폭 — 17 + 16 > 32
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    bad        = good;
    bad._x     = 1;
    bad._width = constant::InvalidIndex::kUint32; // x + width 가 넘친다
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    bad      = good;
    bad._mip = 2;
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    bad             = good;
    bad._arraySlice = 2;
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    bad         = good;
    bad._height = 0;
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    bad            = good;
    bad._sizeBytes = 16 * 8 - 1;
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    bad        = good;
    bad._pData = nullptr;
    SW_EXPECT_TRUE( check( RHIFormat::R8_UNORM, bad ).isEmpty() );
    SW_EXPECT_TRUE( check( RHIFormat::BC4_UNORM, good ).isEmpty() );
    info._bDepthStencil = SW_TRUE;
    SW_EXPECT_TRUE( check( RHIFormat::D24_UNORM_S8_UINT, good ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedTextureRegionUpload::check( RHITextureHandle{ 1 }, nullptr, good, "test" ).isEmpty() );
}

/**
 * @brief [RHITextureRegionUploadTest] 전체 업로드: 밉마다 블록 행으로 배치하고(BC 의 4 미만 밉도 블록 하나), 마지막 밉 끝까지 바이트가 있어야 한다
 * @details 16×8 BC1(8 B 블록) 밉 3 = 4×2 블록 64 B + 2×1 블록 16 B + 1×1 블록 8 B = 88 B. 변이: 블록 대신 텍셀로 세면 첫째 밉 크기가, 끝 검사를 빼면 87 B 단언이 진다.
 */
SW_TEST_CASE( RHITextureRegionUploadTest, FullUploadLaysOutBlockRows )
{
    SW_EXPECT_LOG( "RHI.TextureUploadRejected" );
    uint8          arrByte[88]{};
    RHITextureInfo info{};
    info._format    = RHIFormat::BC1_UNORM;
    info._width     = 16;
    info._height    = 8;
    info._mipLevels = 3;
    info._arraySize = 1;
    RHITextureUploadDesc desc{};
    desc._pData     = arrByte;
    desc._sizeBytes = sizeof( arrByte );

    const RHICheckedTextureUpload upload = RHICheckedTextureUpload::check( RHITextureHandle{ 1 }, &info, desc, "test" );
    SW_REQUIRE_EQUAL( 3u, upload.getMipCount() );
    SW_EXPECT_EQUAL( 32u, upload.getMip( 0 )._rowBytes );
    SW_EXPECT_EQUAL( 64u, upload.getMip( 0 )._sizeBytes );
    SW_EXPECT_EQUAL( 80u, upload.getMip( 2 )._offsetBytes );
    SW_EXPECT_EQUAL( uint64{ 88 }, upload.getTotalBytes() );

    desc._sizeBytes = 87;
    SW_EXPECT_TRUE( RHICheckedTextureUpload::check( RHITextureHandle{ 1 }, &info, desc, "test" ).isEmpty() );
    desc._sizeBytes = sizeof( arrByte );
    desc._mipLevels = 4; // 텍스처보다 많은 밉
    SW_EXPECT_TRUE( RHICheckedTextureUpload::check( RHITextureHandle{ 1 }, &info, desc, "test" ).isEmpty() );
    desc._mipLevels  = 0;
    desc._arraySlice = 1; // 면 하나뿐
    SW_EXPECT_TRUE( RHICheckedTextureUpload::check( RHITextureHandle{ 1 }, &info, desc, "test" ).isEmpty() );
    desc._arraySlice    = 0;
    info._bDepthStencil = SW_TRUE;
    SW_EXPECT_TRUE( RHICheckedTextureUpload::check( RHITextureHandle{ 1 }, &info, desc, "test" ).isEmpty() );
}

/**
 * @brief [RHITextureReadbackTest] 되읽기 검사 하나가 다섯 백엔드의 규칙이다: 밉 · 면 범위, 블록 행 배치, 깊이는 float32 성분 하나
 * @details 16×8 BC1 밉 3 · 면 6(큐브)의 밉 2 는 1×1 블록 8 B 다. 깊이 32×16 은 텍셀마다 4 B 다(네이티브 D24S8 · D32 와 상관없이).
 *          변이: 면 검사를 지우면 면 6 단언이, 깊이를 서술 형식으로 세면 깊이 행 바이트 단언이, 블록 대신 텍셀로 세면 밉 2 크기 단언이 진다.
 */
SW_TEST_CASE( RHITextureReadbackTest, CheckOwnsMipSliceAndLayout )
{
    SW_EXPECT_LOG( "RHI.TextureReadbackRejected" );
    RHITextureInfo info{};
    info._format    = RHIFormat::BC1_UNORM;
    info._width     = 16;
    info._height    = 8;
    info._mipLevels = 3;
    info._arraySize = kCubeFaceCount;

    const RHICheckedTextureReadback readback = RHICheckedTextureReadback::check( RHITextureHandle{ 1 }, &info, 2, 5, "test" );
    SW_REQUIRE_FALSE( readback.isEmpty() );
    SW_EXPECT_EQUAL( 8u, readback.getLayout()._rowBytes );
    SW_EXPECT_EQUAL( 8u, readback.getLayout()._sizeBytes );
    SW_EXPECT_EQUAL( 4u, readback.getLayout()._width );
    SW_EXPECT_EQUAL( 5u, readback.getArraySlice() );

    SW_EXPECT_TRUE( RHICheckedTextureReadback::check( RHITextureHandle{ 1 }, &info, 3, 0, "test" ).isEmpty() );              // 밉 범위 밖
    SW_EXPECT_TRUE( RHICheckedTextureReadback::check( RHITextureHandle{ 1 }, &info, 0, kCubeFaceCount, "test" ).isEmpty() ); // 면 범위 밖
    SW_EXPECT_TRUE( RHICheckedTextureReadback::check( RHITextureHandle{ 1 }, nullptr, 0, 0, "test" ).isEmpty() );            // 산 텍스처가 아니다

    RHITextureInfo depth{};
    depth._format                                 = constant::render::kDepthStencilFormat;
    depth._width                                  = 32;
    depth._height                                 = 16;
    depth._mipLevels                              = 1;
    depth._arraySize                              = 1;
    depth._bDepthStencil                          = SW_TRUE;
    const RHICheckedTextureReadback depthReadback = RHICheckedTextureReadback::check( RHITextureHandle{ 1 }, &depth, 0, 0, "test" );
    SW_REQUIRE_FALSE( depthReadback.isEmpty() );
    SW_EXPECT_TRUE( depthReadback.isDepth() );
    SW_EXPECT_EQUAL( 32u * 4u, depthReadback.getLayout()._rowBytes );

    RHITextureInfo unknown = depth;
    unknown._format        = RHIFormat::Unknown;
    unknown._bDepthStencil = SW_FALSE;
    SW_EXPECT_TRUE( RHICheckedTextureReadback::check( RHITextureHandle{ 1 }, &unknown, 0, 0, "test" ).isEmpty() ); // 배치를 모르는 형식
}

/**
 * @brief [RHITextureReadbackTest] 공용 입구(`submitTextureReadback`)는 검사를 지난 되읽기만 백엔드에 넘기고, 결과 배치를 입구가 채운다
 * @details 가짜 텍스처는 4×4 RGBA8 밉 하나다. 변이: 입구가 검사를 건너뛰면 제출 수가 2 가 된다.
 */
SW_TEST_CASE( RHITextureReadbackTest, FrontRejectsBeforeTheBackend )
{
    SW_EXPECT_LOG( "RHI.TextureReadbackRejected" );
    FakeTransferFactory factory;
    RHITextureMipSpan   layout{};
    SW_EXPECT_TRUE( factory.submitTextureReadback( RHITextureHandle{ 1 }, 0, 0, layout ).isAccepted() );
    SW_EXPECT_EQUAL( kFakeTextureExtent * 4, layout._rowBytes );
    SW_EXPECT_FALSE( factory.submitTextureReadback( RHITextureHandle{ 1 }, 1, 0, layout ).isAccepted() );
    SW_EXPECT_EQUAL( 1u, factory._submitCount );
}

/**
 * @brief [RHITransferTest] 티켓과 제출 결과의 모양: 시리얼 0 은 무효이고, Busy · Rejected 는 티켓을 주지 않으며, 티켓은 장치 세대까지 같아야 같다
 */
SW_TEST_CASE( RHITransferTest, TicketAndSubmitShape )
{
    SW_EXPECT_FALSE( RHITransferTicket{}.isValid() );
    SW_EXPECT_TRUE( ( RHITransferTicket{ 1, 1 } ).isValid() );
    SW_EXPECT_TRUE( ( RHITransferTicket{ 7, 2 } ) == ( RHITransferTicket{ 7, 2 } ) );
    SW_EXPECT_TRUE( ( RHITransferTicket{ 7, 2 } ) != ( RHITransferTicket{ 8, 2 } ) );
    SW_EXPECT_TRUE( ( RHITransferTicket{ 7, 2 } ) != ( RHITransferTicket{ 7, 3 } ) ); // 같은 시리얼이라도 다른 장치의 티켓이다

    const RHITransferSubmit accepted = RHITransferSubmit::makeAccepted( 5, 3 );
    SW_EXPECT_TRUE( accepted.isAccepted() );
    SW_EXPECT_EQUAL( uint64( 5 ), accepted._ticket._serial );
    SW_EXPECT_EQUAL( 3u, accepted._ticket._deviceGeneration );
    SW_EXPECT_FALSE( RHITransferSubmit::makeBusy().isAccepted() );
    SW_EXPECT_FALSE( RHITransferSubmit::makeBusy()._ticket.isValid() );
    SW_EXPECT_FALSE( RHITransferSubmit::makeRejected().isAccepted() );
    SW_EXPECT_FALSE( RHITransferSubmit{}.isAccepted() ); // 기본값은 Rejected
}

/**
 * @brief [RHITransferTest] 시리얼 0 이나 세대 0 으로 받아들인 제출을 만들면 Debug 에서 단언이 걸린다(백엔드의 실수를 잡는다)
 */
SW_TEST_CASE( RHITransferTest, AcceptingSerialZeroTripsAnAssert )
{
    test::ScopedAssertCapture assertCapture;
    const RHITransferSubmit   zeroSerial = RHITransferSubmit::makeAccepted( 0, 1 );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
    SW_EXPECT_FALSE( zeroSerial.isAccepted() ); // 단언 뒤에도 무효 티켓이라 받아들인 것으로 치지 않는다
    const RHITransferSubmit zeroGeneration = RHITransferSubmit::makeAccepted( 4, 0 );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
    (void)zeroGeneration; // 세대 0 은 단언만 확인한다
}

/**
 * @brief [RHITransferTest] 시리얼 발급기는 장치가 받은 세대를 티켓에 싣는다(세대 번호는 장치를 만드는 등록표가 붙인다 — `RHIBackendRegistrySubsystem::createDevice`)
 */
SW_TEST_CASE( RHITransferTest, SerialsCarryTheDeviceGeneration )
{
    const RHITransferSerials serialsA{ 1 };
    const RHITransferSerials serialsB{ 2 };
    SW_EXPECT_TRUE( serialsA.getGeneration() == 1 );
    SW_EXPECT_TRUE( serialsA.getGeneration() != serialsB.getGeneration() );
}

/**
 * @brief [RHITransferTest] 티켓 대기: Pending 이 몇 번 돈 뒤 Ready 면 true, Failed 는 곧바로 false 로 돌아온다(시간 초과는 `SubmitWhileBusyRetriesBusyButNotRejected`)
 */
SW_TEST_CASE( RHITransferTest, WaitForTransferStopsOnReadyAndFailed )
{
    FakeTransferFactory     factory;
    const RHITransferTicket ticket{ 1, kFakeDeviceGeneration };
    factory._pendingCountBeforeFinal = 2;
    SW_EXPECT_TRUE( RHITransferUtil::waitForTransfer( factory, ticket ) );
    SW_EXPECT_EQUAL( 3u, factory._pollCount );

    factory._pollCount               = 0;
    factory._pendingCountBeforeFinal = 0;
    factory._finalStatus             = AsyncLoadState::Failed;
    SW_EXPECT_FALSE( RHITransferUtil::waitForTransfer( factory, ticket ) );
    SW_EXPECT_EQUAL( 1u, factory._pollCount );
}

/**
 * @brief [RHITransferTest] 제출 재시도: Busy 는 다시 제출하고, Rejected 는 다시 시도하지 않으며, 시간이 다 되면 false(마지막 결과는 Busy 그대로)다
 */
SW_TEST_CASE( RHITransferTest, SubmitWhileBusyRetriesBusyButNotRejected )
{
    SW_EXPECT_LOG( "RHI.TransferTimedOut" );
    constexpr Duration kTimeout = Duration::fromSeconds( 10 );
    int32             submitCount{ 0 };
    RHITransferSubmit accepted{};
    SW_EXPECT_TRUE( RHITransferUtil::submitWhileBusy( [&submitCount]()
    { return ++submitCount >= 3 ? RHITransferSubmit::makeAccepted( 9, 1 ) : RHITransferSubmit::makeBusy(); }, accepted, kTimeout ) );
    SW_EXPECT_TRUE( accepted.isAccepted() );
    SW_EXPECT_EQUAL( 3, submitCount );

    submitCount = 0;
    RHITransferSubmit rejected{};
    SW_EXPECT_TRUE( RHITransferUtil::submitWhileBusy( [&submitCount]()
    {
        ++submitCount;
        return RHITransferSubmit::makeRejected();
    }, rejected, kTimeout ) );
    SW_EXPECT_FALSE( rejected.isAccepted() );
    SW_EXPECT_EQUAL( 1, submitCount );

    RHITransferSubmit stuck{};
    SW_EXPECT_FALSE( RHITransferUtil::submitWhileBusy( []()
    { return RHITransferSubmit::makeBusy(); }, stuck, Duration::zero() ) );
    SW_EXPECT_TRUE( stuck._result == RHISubmitResult::Busy ); // Rejected 로 바꿔 쓰지 않는다
}

/**
 * @brief [RHITransferTest] 시리얼 발급기: 판정은 무효 · 다른 세대 · 발급 전 시리얼이 Failed, 워터마크 아래가 Ready, 나머지는 Pending 이고, 장치 손실 뒤 Pending 은 Failed 다
 */
SW_TEST_CASE( RHITransferTest, SerialsClassifyTicketsByWatermarkAndGeneration )
{
    SW_EXPECT_LOG( "RHI.TransferTicketInvalid" );
    RHITransferSerials serials{ 1 };
    const uint64       first  = serials.issue();
    const uint64       second = serials.issue();
    SW_EXPECT_EQUAL( uint64( 1 ), first );
    SW_EXPECT_EQUAL( uint64( 2 ), second );

    const RHITransferTicket firstTicket{ first, serials.getGeneration() };
    const RHITransferTicket secondTicket{ second, serials.getGeneration() };
    SW_EXPECT_TRUE( serials.classify( firstTicket ) == AsyncLoadState::Pending );

    serials.advanceWatermark( first );
    SW_EXPECT_TRUE( serials.classify( firstTicket ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( serials.classify( firstTicket ) == AsyncLoadState::Ready ); // 다시 물어도 Ready 다
    SW_EXPECT_TRUE( serials.classify( secondTicket ) == AsyncLoadState::Pending );

    serials.advanceWatermark( 0 ); // 워터마크는 내려가지 않는다
    SW_EXPECT_EQUAL( first, serials.getWatermark() );

    // bindless 등록 보호: 전송한 적 없거나 첫 업로드가 끝났으면 통과하고(뒤의 구간 갱신이 남아도), 첫 업로드가 남은 텍스처는 거절한다(입구가 알린다 — RHIResourceFrontTest).
    RHITextureTransferSerials neverUploaded;
    SW_EXPECT_TRUE( serials.isFirstUploadComplete( neverUploaded ) );
    RHITextureTransferSerials updatedAfterFirst;
    updatedAfterFirst.recordWrite( first );
    updatedAfterFirst.recordWrite( second );
    SW_EXPECT_TRUE( serials.isFirstUploadComplete( updatedAfterFirst ) );
    SW_EXPECT_EQUAL( second, updatedAfterFirst._lastSerial.load() ); // 파괴 미루기는 마지막 전송을 기다린다
    RHITextureTransferSerials firstPending;
    firstPending.recordWrite( second );
    firstPending.recordWrite( first ); // 늦게 적은 작은 시리얼은 마지막을 덮지 않는다
    SW_EXPECT_EQUAL( second, firstPending._lastSerial.load() );
    SW_EXPECT_FALSE( serials.isFirstUploadComplete( firstPending ) );
    // 결함: DX12 가 되읽기를 쓰기로 적어, CPU 로 읽는 중인 렌더 타깃이 등록할 수 없는 텍스처가 됐다(렌더 타깃 창의 나눠 보기가 빈 그림이었다).
    RHITextureTransferSerials readbackPending;
    readbackPending.recordReadback( second );
    SW_EXPECT_TRUE( serials.isFirstUploadComplete( readbackPending ) );
    SW_EXPECT_EQUAL( second, readbackPending.getLastSerial() ); // 파괴는 되읽기도 기다린다

    serials.markLost();
    SW_EXPECT_TRUE( serials.classify( firstTicket ) == AsyncLoadState::Ready ); // 이미 끝난 일은 그대로다
    SW_EXPECT_TRUE( serials.classify( secondTicket ) == AsyncLoadState::Failed );

    RHITransferSerials other{ 2 };
    SW_EXPECT_TRUE( other.classify( RHITransferTicket{} ) == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( other.classify( RHITransferTicket{ 1, serials.getGeneration() } ) == AsyncLoadState::Failed ); // 다른 장치(세대)의 티켓
    SW_EXPECT_TRUE( other.classify( RHITransferTicket{ 1, other.getGeneration() } ) == AsyncLoadState::Failed );   // 발급한 적 없는 시리얼
}

/**
 * @brief [RHITransferTest] 펜스 줄: 끝난 제출은 앞에서부터 연속으로만 워터마크를 올린다. 뒤의 것이 먼저 끝나도 앞이 끝나기 전에는 Ready 가 아니다
 */
SW_TEST_CASE( RHITransferTest, FenceQueueRaisesWatermarkOnlyOverAContiguousPrefix )
{
    struct FakeFence
    {
        bool _bDone;
    };

    RHITransferSerials               serials{ 1u }; // 장치 세대 — 시험 장치 하나
    RHITransferFenceQueue<FakeFence> queue{ serials };
    const uint64                     first  = queue.enqueue( FakeFence{ false } );
    const uint64                     second = queue.enqueue( FakeFence{ true } ); // 뒤의 제출이 먼저 끝났다
    const uint64                     third  = queue.enqueue( FakeFence{ false } );
    SW_EXPECT_EQUAL( 3u, queue.getPendingCount() );

    uint32     retiredCount{ 0 };
    const auto isDone = []( FakeFence& probe )
    { return probe._bDone; };
    const auto retire = [&retiredCount]( FakeFence& )
    { ++retiredCount; };

    SW_EXPECT_FALSE( queue.retireDone( isDone, retire ) ); // 맨 앞이 안 끝났다
    SW_EXPECT_EQUAL( uint64( 0 ), serials.getWatermark() );
    SW_EXPECT_FALSE( serials.isComplete( second ) );

    // 맨 앞이 끝나면 앞의 둘이 함께 빠지고 워터마크는 둘째까지 오른다. 셋째는 아직이다.
    // (probe 를 줄 안에서 바꿀 수 없으므로 isDone 이 시리얼 대신 호출 횟수로 답한다.)
    uint32     askCount{ 0 };
    const auto isDoneFirstTwo = [&askCount]( FakeFence& )
    { return ++askCount <= 2; };
    SW_EXPECT_TRUE( queue.retireDone( isDoneFirstTwo, retire ) );
    SW_EXPECT_EQUAL( 2u, retiredCount );
    SW_EXPECT_EQUAL( second, serials.getWatermark() );
    SW_EXPECT_TRUE( serials.isComplete( first ) );
    SW_EXPECT_FALSE( serials.isComplete( third ) );
    SW_EXPECT_EQUAL( 1u, queue.getPendingCount() );

    queue.retireAll( retire ); // 장치가 쉬었다 — 남은 것이 모두 끝난 것이다
    SW_EXPECT_EQUAL( 3u, retiredCount );
    SW_EXPECT_TRUE( serials.isComplete( third ) );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
}

/**
 * @brief [RHITransferTest] 장치를 잃은 뒤에는 워터마크가 오르지 않는다 — 끝나지 않은 전송은 `retireAll` 로 걷어도 `Ready` 가 아니다
 * @details 결함: DX11 · GL 의 `waitIdle` 이 대기에 실패해 장치를 잃고도 `retireAll` 을 불러, 끝나지 않은 업로드 · 되읽기가 성공으로 보였다.
 */
SW_TEST_CASE( RHITransferTest, LostDeviceNeverRaisesTheWatermark )
{
    struct FakeFence
    {
        bool _bDone;
    };

    RHITransferSerials               serials{ 1u };
    RHITransferFenceQueue<FakeFence> queue{ serials };
    const uint64                     done     = queue.enqueue( FakeFence{ true } );
    const uint64                     inFlight = queue.enqueue( FakeFence{ false } );

    uint32     retiredCount{ 0 };
    const auto isDone = []( FakeFence& probe )
    { return probe._bDone; };
    const auto retire = [&retiredCount]( FakeFence& )
    { ++retiredCount; };
    SW_EXPECT_TRUE( queue.retireDone( isDone, retire ) );

    serials.markLost();
    queue.retireAll( retire );
    SW_EXPECT_EQUAL( 2u, retiredCount ); // Probe 는 놓는다
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
    SW_EXPECT_EQUAL( done, serials.getWatermark() );
    const RHITransferTicket doneTicket{ done, serials.getGeneration() };
    const RHITransferTicket inFlightTicket{ inFlight, serials.getGeneration() };
    SW_EXPECT_TRUE( serials.classify( doneTicket ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( serials.classify( inFlightTicket ) == AsyncLoadState::Failed );
}

/**
 * @brief [RHITransferTest] 두 큐(그래픽스 · 복사)의 작업이 한 줄에 섞여도 워터마크는 덜 끝난 큐에서 멈춘다(DX12 `retireCompletedTransfers` 의 판정 꼴)
 * @details 작업마다 자기 큐의 펜스 값을 들고, 판정은 그 큐의 완료 값과 견준다. 복사 큐가 앞서 끝나도 먼저 낸 그래픽스 큐 작업이 끝나기 전에는 Ready 가 아니다.
 *          변이: 판정이 큐를 가리지 않고 한 펜스 값만 보면 둘째 단언(복사만 끝남)에서 워터마크가 오른다.
 */
SW_TEST_CASE( RHITransferTest, FenceQueueStopsAtTheSlowerOfTwoQueues )
{
    struct QueueJob
    {
        uint64 _fenceValue;
        bool   _bCopyQueue;
    };

    RHITransferSerials              serials{ 1u };
    RHITransferFenceQueue<QueueJob> queue{ serials };
    const uint64                    graphicsFirst = queue.enqueue( QueueJob{ 1, false } );
    const uint64                    copyFirst     = queue.enqueue( QueueJob{ 1, true } );
    const uint64                    copySecond    = queue.enqueue( QueueJob{ 2, true } );

    uint64     completedGraphics{ 0 };
    uint64     completedCopy{ 0 };
    const auto isDone = [&]( const QueueJob& job )
    { return job._fenceValue <= ( job._bCopyQueue ? completedCopy : completedGraphics ); };
    const auto retire = []( QueueJob& ) {};

    completedCopy = 2; // 복사 큐가 둘 다 끝냈다
    SW_EXPECT_FALSE( queue.retireDone( isDone, retire ) );
    SW_EXPECT_FALSE( serials.isComplete( copyFirst ) );

    completedGraphics = 1;
    SW_EXPECT_TRUE( queue.retireDone( isDone, retire ) );
    SW_EXPECT_TRUE( serials.isComplete( graphicsFirst ) );
    SW_EXPECT_EQUAL( copySecond, serials.getWatermark() );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
}

/**
 * @brief [RHITransferTest] 전송 작업 풀: 큐 종류별로 따로 돌려주고, 비면 false 이며 꺼낼 칸을 건드리지 않고, takeAll 이 두 쪽을 모두 비운다
 * @details 변이: 복사 큐 쪽과 그 밖 쪽을 한 목록으로 두면 둘째 단언(복사 큐에서 꺼낸 값)이 7 대신 3 이다.
 */
SW_TEST_CASE( RHITransferTest, TransferJobPoolKeepsQueueTypesApart )
{
    RHITransferJobPool<uint32> pool;
    pool.release( true, 7u );
    pool.release( false, 3u ); // 한 목록이면 맨 뒤의 이것이 먼저 나온다

    uint32 job{ 0 };
    SW_EXPECT_TRUE( pool.tryAcquire( true, job ) );
    SW_EXPECT_EQUAL( 7u, job );
    SW_EXPECT_FALSE( pool.tryAcquire( true, job ) );
    SW_EXPECT_EQUAL( 7u, job );

    pool.release( true, 9u );
    vector<uint32> listTaken;
    pool.takeAll( listTaken );
    SW_EXPECT_EQUAL( size_t{ 2 }, listTaken.size() );
    SW_EXPECT_FALSE( pool.tryAcquire( false, job ) );
}

/**
 * @brief [RHITransferTest] 읽기 보관표: 결과는 한 번만 나가고, 업로드 티켓(없는 시리얼)과 두 번째 가져가기는 false 다
 */
SW_TEST_CASE( RHITransferTest, PendingReadbackTableGivesEachResultOnce )
{
    RHIPendingReadbackTable<vector<uint8>> table;
    table.add( 4, vector<uint8>( 3, 9 ) );

    vector<uint8> bytes;
    SW_EXPECT_FALSE( table.take( 5, bytes ) ); // 읽기가 아닌 시리얼
    SW_EXPECT_TRUE( table.take( 4, bytes ) );
    SW_EXPECT_EQUAL( size_t( 3 ), bytes.size() );
    SW_EXPECT_FALSE( table.take( 4, bytes ) ); // 이미 가져갔다
}

/**
 * @brief [RHITransferTest] 되읽기 드라이버: 폴링은 Pending 일 때만 걷기 훅을 부르고, 가져가기는 Ready 이고 표에 있을 때만 읽기 훅에 넘기며, 버리기는 이 장치 세대의 티켓만 놓는다
 * @details 다섯 백엔드의 `pollTransfer` · `takeTextureReadback` · `discardTextureReadback` 몸통이 이 셋이다. 변이: 걷기 훅이 false 인데 다시 판정하면 첫 단언이,
 *          Ready 검사를 빼면 Pending 가져가기가 표를 비워 Ready 가져가기 단언이, 세대 검사를 빼면 다른 세대 버리기가 훅을 불러 0 단언이 진다.
 */
SW_TEST_CASE( RHITransferTest, TextureTransferUtilPollsTakesAndDiscardsReadbacks )
{
    SW_EXPECT_LOG( "RHI.TakeTextureReadbackNotCompleted" );
    SW_EXPECT_LOG( "RHI.TakeTextureReadbackNotPending" );
    RHITransferSerials      serials{ kFakeDeviceGeneration };
    const RHITransferTicket ticket{ serials.issue(), serials.getGeneration() };
    uint32                  retireCount{ 0 };
    const auto              retireWithoutGPU = [&retireCount]()
    {
        ++retireCount;
        return false; // GL 이 컨텍스트를 빌리지 못한 꼴
    };
    const auto retireFinished = [&retireCount, &serials, ticket]()
    {
        ++retireCount;
        serials.advanceWatermark( ticket._serial );
        return true;
    };
    SW_EXPECT_TRUE( RHITextureTransferUtil::pollTransfer( serials, ticket, retireWithoutGPU ) == AsyncLoadState::Pending );
    SW_EXPECT_TRUE( RHITextureTransferUtil::pollTransfer( serials, ticket, retireFinished ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( RHITextureTransferUtil::pollTransfer( serials, ticket, retireWithoutGPU ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 2u, retireCount ); // 이미 끝난 티켓은 걷지 않는다

    RHIPendingReadbackTable<uint32> table;
    table.add( ticket._serial, 42u );
    uint32     readValue{ 0 };
    const auto read = [&readValue]( uint32& payload )
    {
        readValue = payload;
        return true;
    };
    SW_EXPECT_FALSE( RHITextureTransferUtil::takeReadback( AsyncLoadState::Pending, table, ticket, "Fake", read ) );
    SW_EXPECT_TRUE( RHITextureTransferUtil::takeReadback( AsyncLoadState::Ready, table, ticket, "Fake", read ) ); // 끝나기 전의 호출은 꺼내지 않았다
    SW_EXPECT_EQUAL( 42u, readValue );
    SW_EXPECT_FALSE( RHITextureTransferUtil::takeReadback( AsyncLoadState::Ready, table, ticket, "Fake", read ) ); // 두 번 가져가지 않는다

    uint32     releaseCount{ 0 };
    const auto release = [&releaseCount]( uint32& )
    { ++releaseCount; };
    table.add( ticket._serial, 7u );
    RHITextureTransferUtil::discardReadback( serials, table, RHITransferTicket{ ticket._serial, serials.getGeneration() + 1 }, release );
    SW_EXPECT_EQUAL( 0u, releaseCount ); // 다른 장치 세대의 티켓은 건드리지 않는다
    RHITextureTransferUtil::discardReadback( serials, table, ticket, release );
    RHITextureTransferUtil::discardReadback( serials, table, ticket, release ); // 이미 버렸다
    SW_EXPECT_EQUAL( 1u, releaseCount );
    uint32 dropped{ 0 };
    SW_EXPECT_FALSE( table.take( ticket._serial, dropped ) );
}

/**
 * @brief [RHITransferTest] 동기 변형: Busy 와 Pending 을 지나 끝나고, 거절은 한 번에 false 이며, 읽기는 결과를 가져가거나 버리는 짝이 맞는다
 */
SW_TEST_CASE( RHITransferTest, AndWaitHelpersRetryBusyAndPairTakeOrDiscard )
{
    uint8                      arrTexel[kFakeTextureBytes]{};
    const RHITextureUploadDesc uploadDesc = makeFakeUpload( arrTexel );
    FakeTransferFactory        uploadFactory;
    uploadFactory._busyCountBeforeAccept   = 2;
    uploadFactory._pendingCountBeforeFinal = 3;
    SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( uploadFactory, RHITextureHandle{ 1 }, uploadDesc ) );
    SW_EXPECT_EQUAL( 3u, uploadFactory._submitCount ); // Busy 두 번 + 받아들임
    SW_EXPECT_EQUAL( 4u, uploadFactory._pollCount );   // Pending 세 번 + Ready

    FakeTransferFactory rejectFactory;
    rejectFactory._bRejectSubmit = SW_TRUE;
    SW_EXPECT_FALSE( RHITransferUtil::uploadTexture2DAndWait( rejectFactory, RHITextureHandle{ 1 }, uploadDesc ) );
    SW_EXPECT_EQUAL( 1u, rejectFactory._submitCount ); // 거절은 다시 시도하지 않는다
    SW_EXPECT_EQUAL( 0u, rejectFactory._pollCount );

    vector<uint8>       bytes;
    RHITextureMipSpan   layout{};
    FakeTransferFactory readFactory;
    readFactory._pendingCountBeforeFinal = 1;
    SW_EXPECT_TRUE( RHITransferUtil::readbackTexture2DAndWait( readFactory, RHITextureHandle{ 1 }, 0, 0, bytes, layout ) );
    SW_EXPECT_EQUAL( 1u, readFactory._takeCount );
    SW_EXPECT_EQUAL( 0u, readFactory._discardCount ); // 가져갔으니 버릴 것이 없다
    SW_EXPECT_EQUAL( size_t( 4 ), bytes.size() );

    FakeTransferFactory failFactory;
    failFactory._finalStatus = AsyncLoadState::Failed;
    SW_EXPECT_FALSE( RHITransferUtil::readbackTexture2DAndWait( failFactory, RHITextureHandle{ 1 }, 0, 0, bytes, layout ) );
    SW_EXPECT_EQUAL( 0u, failFactory._takeCount );
    SW_EXPECT_EQUAL( 1u, failFactory._discardCount ); // 실패한 읽기는 결과를 버린다
}

/**
 * @brief [RHITransferTest] PendingReadback: 가져가지 않고 사라지면 소멸자가 버리고, 가져가면 버리지 않으며, 이동하면 소유가 옮겨 가고, 끝나기 전에 놓아도 소멸자가 버린다
 */
SW_TEST_CASE( RHITransferTest, PendingReadbackDiscardsWhatIsNeverTaken )
{
    FakeTransferFactory factory;
    {
        RHITransferUtil::PendingReadback pending{
            factory, RHITransferTicket{ 1, kFakeDeviceGeneration }
        };
        SW_EXPECT_TRUE( PendingReadbackTestAccess::isValid( pending ) );
    }
    SW_EXPECT_EQUAL( 1u, factory._discardCount );

    {
        RHITransferUtil::PendingReadback pending{
            factory, RHITransferTicket{ 2, kFakeDeviceGeneration }
        };
        vector<uint8> bytes;
        SW_EXPECT_TRUE( pending.take( bytes ) );
        SW_EXPECT_FALSE( PendingReadbackTestAccess::isValid( pending ) );
    }
    SW_EXPECT_EQUAL( 1u, factory._discardCount ); // 가져간 것은 버리지 않는다

    {
        RHITransferUtil::PendingReadback first{
            factory, RHITransferTicket{ 3, kFakeDeviceGeneration }
        };
        RHITransferUtil::PendingReadback second{ std::move( first ) };
        SW_EXPECT_FALSE( PendingReadbackTestAccess::isValid( first ) ); // NOLINT(bugprone-use-after-move): 옮긴 뒤 비었는지가 이 단언이 보는 것이다
        SW_EXPECT_TRUE( PendingReadbackTestAccess::isValid( second ) );
    }
    SW_EXPECT_EQUAL( 2u, factory._discardCount ); // 이동한 뒤에도 한 번만 버린다

    factory._pendingCountBeforeFinal = 1000000;
    {
        RHITransferUtil::PendingReadback pending{
            factory, RHITransferTicket{ 4, kFakeDeviceGeneration }
        };
        SW_EXPECT_TRUE( pending.poll() == AsyncLoadState::Pending ); // 기다리다 포기하고 놓는다
    }
    SW_EXPECT_EQUAL( 3u, factory._discardCount );
}

/**
 * @brief [RHITransferTest] 막힌 구간(`ScopedForbidBlockingTransfer`) 안에서 동기 변형을 부르면 Debug 에서 단언이 걸리고, 구간 밖에서는 걸리지 않는다
 */
SW_TEST_CASE( RHITransferTest, BlockingHelpersAssertInsideAForbiddenScope )
{
    FakeTransferFactory        factory;
    uint8                      arrTexel[kFakeTextureBytes]{};
    const RHITextureUploadDesc desc = makeFakeUpload( arrTexel );
    test::ScopedAssertCapture  assertCapture;

    SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( factory, RHITextureHandle{ 1 }, desc ) );
    SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
    {
        const RHITransferUtil::ScopedForbidBlockingTransfer forbid;
        SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( factory, RHITextureHandle{ 1 }, desc ) ); // 단언은 세어질 뿐 코드는 이어진다
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_TRUE( assertCapture.getCount() >= 1 );
    }
    const uint32 insideScopeCount = assertCapture.getCount();
    SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( factory, RHITextureHandle{ 1 }, desc ) );
    SW_EXPECT_EQUAL( insideScopeCount, assertCapture.getCount() ); // 스코프를 벗어나면 다시 허용된다
}

/**
 * @brief [RHITransferTest] 읽기 티켓(`PendingReadback`)을 쥔 스레드가 제출하는 동기 변형을 부르면 Debug 에서 단언이 걸리고, 놓거나 가져간 뒤에는 걸리지 않는다
 */
SW_TEST_CASE( RHITransferTest, BlockingSubmitsAssertWhileAReadbackTicketIsHeld )
{
    FakeTransferFactory        factory;
    uint8                      arrTexel[kFakeTextureBytes]{};
    const RHITextureUploadDesc desc = makeFakeUpload( arrTexel );
    test::ScopedAssertCapture  assertCapture;

    {
        RHITransferUtil::PendingReadback pending{
            factory, RHITransferTicket{ 1, kFakeDeviceGeneration }
        };
        SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( factory, RHITextureHandle{ 1 }, desc ) ); // 단언은 세어질 뿐 코드는 이어진다
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_TRUE( assertCapture.getCount() >= 1 );
    }
    const uint32 heldCount = assertCapture.getCount();
    SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( factory, RHITextureHandle{ 1 }, desc ) );
    SW_EXPECT_EQUAL( heldCount, assertCapture.getCount() ); // 놓으면 다시 허용된다

    RHITransferUtil::PendingReadback taken{
        factory, RHITransferTicket{ 2, kFakeDeviceGeneration }
    };
    vector<uint8> bytes;
    SW_EXPECT_TRUE( taken.take( bytes ) );
    SW_EXPECT_TRUE( RHITransferUtil::uploadTexture2DAndWait( factory, RHITextureHandle{ 1 }, desc ) );
    SW_EXPECT_EQUAL( heldCount, assertCapture.getCount() ); // 가져간 티켓은 세지 않는다
}

SW_TEST_FILE_END()
