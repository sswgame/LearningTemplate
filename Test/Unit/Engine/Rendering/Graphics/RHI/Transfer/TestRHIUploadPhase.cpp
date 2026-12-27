/**
 * @file TestRHIUploadPhase.cpp
 * @brief 구조 버퍼 업로드가 업로드 구간 토큰(`RHIUploadPhase`)으로만 열리는가, 준비 단계의 업로드가 그대로 도는가, 토큰이 그래프 기록 구간까지 살면 멈추는가입니다(nogpu).
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestRHIUploadPhase )

using namespace sw;

namespace
{
    /** @brief `RHIStructuredBuffer::upload` 를 @p TFirst 를 첫 인자로 부를 수 있는지입니다(부를 수 없으면 대입 실패로 false). */
    template <typename TFirst, typename = void>
    struct CanUploadWith : std::false_type
    {
    };
    template <typename TFirst>
    struct CanUploadWith<TFirst, std::void_t<decltype( std::declval<const RHIStructuredBuffer&>().upload( std::declval<TFirst>(), nullptr, 0u, 0u ) )>> : std::true_type
    {
    };

    /** @brief `RHIStructuredBuffer::uploadDirtyRegions` 를 @p TFirst 를 첫 인자로 부를 수 있는지입니다. */
    template <typename TFirst, typename = void>
    struct CanUploadRegionsWith : std::false_type
    {
    };
    template <typename TFirst>
    struct CanUploadRegionsWith<TFirst, std::void_t<decltype( std::declval<const RHIStructuredBuffer&>().uploadDirtyRegions( std::declval<TFirst>(), nullptr, 0u,
                                                                                                                             std::declval<vector<RHIBufferCopyRegion>&>() ) )>>
        : std::true_type
    {
    };
} // namespace

/**
 * @brief [RHIUploadPhaseTest] 장치만으로는 업로드를 부를 수 없고 토큰은 바깥에서 만들거나 옮길 수 없다 — 토큰을 받은 준비 단계만 올린다
 * @details 변이: 업로드에 장치 오버로드를 되살리거나 토큰 생성자를 공개하거나 복사 · 이동을 열면 해당 단언이 진다.
 */
SW_TEST_CASE( RHIUploadPhaseTest, UploadNeedsAPhaseToken )
{
    SW_EXPECT_FALSE( CanUploadWith<IRHIDevice*>::value );
    SW_EXPECT_FALSE( CanUploadWith<IRHIDevice&>::value );
    SW_EXPECT_FALSE( CanUploadRegionsWith<IRHIDevice*>::value );
    SW_EXPECT_TRUE( CanUploadWith<const RHIUploadPhase&>::value );
    SW_EXPECT_TRUE( CanUploadRegionsWith<const RHIUploadPhase&>::value );

    constexpr bool bConstructibleFromDevice = std::is_constructible_v<RHIUploadPhase, IRHIDevice&>; // 매크로 인자에 쉼표를 넣지 않는다
    SW_EXPECT_FALSE( bConstructibleFromDevice );
    SW_EXPECT_FALSE( std::is_copy_constructible_v<RHIUploadPhase> );
    SW_EXPECT_FALSE( std::is_move_constructible_v<RHIUploadPhase> );
    SW_EXPECT_FALSE( std::is_copy_assignable_v<RHIUploadPhase> );
}

/**
 * @brief [RHIUploadPhaseTest] 준비 단계(렌더 스레드의 그래프 기록 밖)에서 연 토큰으로 올린 갱신은 팩토리에 그대로 닿는다
 * @details 변이: 업로드가 토큰의 장치 대신 다른 길로 가거나 토큰이 갱신을 막으면 갱신 수 단언이 진다.
 */
SW_TEST_CASE( RHIUploadPhaseTest, PreparePhaseUploadReachesTheFactory )
{
    test::FakeRHIDevice device;
    RHIStructuredBuffer buffer;
    SW_REQUIRE_TRUE( buffer.ensureCapacity( &device, sizeof( uint32 ), 4, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource, true, false, nullptr ) );

    const uint32                arrValue[4]{ 1, 2, 3, 4 };
    vector<RHIBufferCopyRegion> listRegion{
        RHIBufferCopyRegion{ 0,  0, sizeof( uint32 )},
        RHIBufferCopyRegion{12, 12, sizeof( uint32 )}
    };
    {
        const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
        SW_EXPECT_TRUE( &phase.getDevice() == &device );
        SW_EXPECT_TRUE( buffer.upload( phase, arrValue, sizeof( arrValue ) ) == RHISubmitResult::Accepted );
        SW_EXPECT_TRUE( buffer.uploadDirtyRegions( phase, arrValue, sizeof( arrValue ), listRegion ) == RHISubmitResult::Accepted );
    }
    SW_EXPECT_EQUAL( 2u, device._bufferUpdateCount );
    buffer.release( &device );
}

/**
 * @brief [RHIUploadPhaseTest] 토큰이 살아 있는 채로 그래프 기록 구간을 열면 개발 구성에서 멈춘다 — 패스 람다가 토큰을 참조로 잡아 그래프 실행까지 끌고 가는 길이다
 * @details 토큰을 닫은 뒤에 연 기록 구간은 멈추지 않는다. 변이: `ScopedPassRecording` 가 열린 구간 수를 보지 않으면 첫 단언이 진다.
 */
SW_TEST_CASE( RHIUploadPhaseTest, PhaseAliveAtPassRecordingStops )
{
    test::FakeRHIDevice       device;
    test::ScopedAssertCapture capture;
    {
        const RHIUploadPhase                 phase = RHIUploadPhaseTestAccess::open( device );
        const IRHIDevice::ScopedPassRecording recordingScope{ device };
    }
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    {
        const IRHIDevice::ScopedPassRecording recordingScope{ device };
    }
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

SW_TEST_FILE_END()
