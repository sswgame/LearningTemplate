/**
 * @file TestAsyncBufferReadback.cpp
 * @brief 비동기 되읽기 고리(`AsyncBufferReadback`)가 GPU 완료 통지의 결과를 보고 읽는가 — `Abandoned` 는 읽지 않고 칸을 격리한다.
 *        메타를 붙인 고리(`AsyncBufferReadbackWithMeta`)는 덮인 메타 칸 · 넘친 요청 · 도착 순서를 본다.
 * @details 가짜 디바이스(`test::FakeRHIDevice`)는 `notifyFrameCompletion` 을 쌓기만 한다. 테스트가 쌓인 통지를 불러 "GPU 가 끝냈다(또는 못 기다렸다)" 를 흉내 낸다.
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/AsyncBufferReadback.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestAsyncBufferReadback )

using namespace sw;

/**
 * @brief [AsyncBufferReadbackTest] `Abandoned` 통지는 읽지 않고 칸을 쓰지 않게 두며, 뒤 요청의 `Completed` 가 그 칸을 다시 푼다
 * @details 변이: 통지 결과를 보지 않고 읽거나(옛 한 채널 해제 콜백) 칸을 먼저 비우면(`_arrBusy` 조기 해제) 읽기 수 · 요청 실패 단언이 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackTest, AbandonedSlotIsNotReadAndStaysBlockedUntilALaterCompletion )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    AsyncBufferReadback      readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );

    for ( uint64 tag = 1; tag <= AsyncBufferReadback::kSlotCount; ++tag )
    {
        SW_REQUIRE_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, tag ) );
    }
    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 100 ) ); // 칸이 모두 날아가는 중
    const vector<RHIFrameCompletionDelegate> listCompletion = RHIDeviceTestAccess::takeFrameCompletions( device );
    SW_REQUIRE_EQUAL( listCompletion.size(), static_cast<size_t>( AsyncBufferReadback::kSlotCount ) );

    // 못 기다린 비우기: 읽지 않고, 칸도 풀지 않는다(GPU 복사 · 매핑이 아직 걸려 있을 수 있다).
    listCompletion[0]( RHIFrameCompletion::Abandoned );
    SW_EXPECT_EQUAL( 0u, device._readbackReadCount );
    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 101 ) );
    vector<uint8> bytes;
    uint64        tag{ 0 };
    SW_EXPECT_FALSE( readback.takeLatest( bytes, tag ) );

    // 뒤 요청이 끝났다 — 그 앞의 GPU 일도 끝났으니(큐 순서) 격리한 칸과 그 칸이 함께 풀린다.
    listCompletion[1]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 1u, device._readbackReadCount );
    SW_REQUIRE_TRUE( readback.takeLatest( bytes, tag ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 2 ), tag );
    SW_EXPECT_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 102 ) );
    SW_EXPECT_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 103 ) );
    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 104 ) );
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackTest] `takeLatest` 는 복사 없이 그릇을 맞바꾼다 — 같은 그릇을 프레임마다 넘겨도 매번 읽은 크기이고, 가져간 뒤에는 새 값이 없다
 * @details 변이: 맞바꾼 그릇의 옛 크기가 남는 구현(크기를 다시 맞추지 않음)이면 크기 단언이 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackTest, TakeLatestReusesTheCallerVectorAcrossRounds )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    AsyncBufferReadback      readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    vector<uint8> bytes( 64, 0xAB ); // 옛 내용이 든 소비자의 그릇
    uint64        tag{ 0 };
    for ( uint64 round = 1; round <= 3; ++round )
    {
        SW_REQUIRE_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, round ) );
        RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
        SW_REQUIRE_TRUE( readback.takeLatest( bytes, tag ) );
        SW_EXPECT_EQUAL( round, tag );
        SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), bytes.size() );
        SW_EXPECT_FALSE( readback.takeLatest( bytes, tag ) ); // 가져간 값은 한 번뿐이다
        SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), bytes.size() ); // 실패한 가져오기는 그릇을 건드리지 않는다
    }
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackTest] 칸이 모두 `Abandoned` 로 격리되면 `request` 가 복사 없는 통지를 걸고, 그 통지의 `Completed` 가 칸을 푼다
 * @details 변이: 격리를 뒤 요청의 `Completed` 로만 풀면 요청이 늘 false 라 통지가 쌓이지 않고 마지막 요청이 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackTest, AllSlotsBlockedRecoverThroughProbeCompletion )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    AsyncBufferReadback      readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    for ( uint64 tag = 1; tag <= AsyncBufferReadback::kSlotCount; ++tag )
    {
        SW_REQUIRE_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, tag ) );
    }
    for ( const RHIFrameCompletionDelegate& completion : RHIDeviceTestAccess::takeFrameCompletions( device ) )
    {
        completion( RHIFrameCompletion::Abandoned );
    }

    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 10 ) );
    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 11 ) ); // 통지는 하나만 건다
    const vector<RHIFrameCompletionDelegate> listProbe = RHIDeviceTestAccess::takeFrameCompletions( device );
    SW_REQUIRE_EQUAL( listProbe.size(), static_cast<size_t>( 1 ) );
    listProbe[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 0u, device._readbackReadCount );
    SW_EXPECT_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 12 ) );
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackTest] `Completed` 인데 읽지 못하면 칸을 비우지 않는다 — 매핑이 걸린 버퍼를 다음 복사의 목적지로 내주지 않는다
 * @details 변이: 읽기 전에 칸을 비우면(옛 `_arrBusy` 조기 해제) 셋째 요청이 성공해 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackTest, FailedReadKeepsTheSlotOutOfUse )
{
    SW_EXPECT_LOG( "AsyncBufferReadback.FailedReadBackSlot" );
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    AsyncBufferReadback      readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    for ( uint64 tag = 1; tag <= AsyncBufferReadback::kSlotCount; ++tag )
    {
        SW_REQUIRE_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, tag ) );
    }

    device._bReadbackReadable = false;
    RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 1u, device._readbackReadCount );
    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 10 ) );
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackTest] 장치를 잃은 뒤의 읽기 실패는 경고하지 않고(손실은 `RHI.DeviceLost` 가 알렸다) 칸은 그대로 격리한다
 * @details 변이: 손실을 보지 않고 경고하면 기대하지 않은 `AsyncBufferReadback.FailedReadBackSlot` 경고로 진다. 손실 갈래에서 칸을 격리하지 않으면 tag 10 요청이 성공해 진다.
 *          손실이 아닐 때의 경고는 `FailedReadKeepsTheSlotOutOfUse` 가 본다.
 */
SW_TEST_CASE( AsyncBufferReadbackTest, FailedReadAfterDeviceLossIsNotWarned )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    AsyncBufferReadback      readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    for ( uint64 tag = 1; tag <= AsyncBufferReadback::kSlotCount; ++tag )
    {
        SW_REQUIRE_TRUE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, tag ) );
    }

    device._bReadbackReadable = false;
    SW_REQUIRE_TRUE( device.debugRemoveDevice() );
    RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 1u, device._readbackReadCount );
    SW_EXPECT_FALSE( readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, 10 ) );
    readback.shutdown();
}

namespace
{
    using MetaReadback = AsyncBufferReadbackWithMeta<uint32>;

    bool requestMeta( MetaReadback& readback, test::FakeRHICommandList& commands, uint32 meta )
    {
        return readback.request( commands, RHIBufferHandle{ 99 }, RHIBufferState::UnorderedAccess, meta );
    }

    /** @brief 가져온 메타 값입니다. 새 것이 없거나 메타가 덮였으면 0 입니다(테스트 메타는 0 을 쓰지 않는다). */
    uint32 takeMeta( MetaReadback& readback, uint64& outSerial )
    {
        vector<uint8>       bytes;
        const uint32* const pMeta = readback.takeLatest( bytes, outSerial );
        return pMeta != nullptr ? *pMeta : 0u;
    }
} // namespace

/**
 * @brief [AsyncBufferReadbackWithMetaTest] 가장 최근 값이 남은 채 요청 번호가 메타 칸 수만큼 돌면, 그 값을 덮인 칸의 메타로 읽지 않고 버린다
 * @details 못 기다린 비우기(`Abandoned`)와 복사 없는 통지가 칸을 풀어 요청 번호만 나아가는 경우다. 변이: 칸의 요청 번호를 맞춰 보지 않으면 9 번 요청의 메타(90)가 나와 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackWithMetaTest, LatestValueOlderThanTheMetaRingIsDropped )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    MetaReadback             readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );

    SW_REQUIRE_TRUE( requestMeta( readback, commands, 10 ) ); // 요청 1
    RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
    uint32 nextMeta = 20;
    for ( uint32 round = 0; round < 2; ++round )
    {
        // 요청 2 ~ 5, 6 ~ 9 는 모두 못 기다린 비우기로 끝나고 복사 없는 통지가 칸을 푼다. 가장 최근 값은 요청 1 그대로다.
        for ( uint32 slot = 0; slot < AsyncBufferReadback::kSlotCount; ++slot )
        {
            SW_REQUIRE_TRUE( requestMeta( readback, commands, nextMeta ) );
            nextMeta += 10;
        }
        for ( const RHIFrameCompletionDelegate& completion : RHIDeviceTestAccess::takeFrameCompletions( device ) )
        {
            completion( RHIFrameCompletion::Abandoned );
        }
        SW_REQUIRE_FALSE( requestMeta( readback, commands, 999 ) );
        const vector<RHIFrameCompletionDelegate> listProbe = RHIDeviceTestAccess::takeFrameCompletions( device );
        SW_REQUIRE_EQUAL( listProbe.size(), static_cast<size_t>( 1 ) );
        listProbe[0]( RHIFrameCompletion::Completed );
    }
    static_assert( MetaReadback::kMetaCount == 8, "요청 9 가 요청 1 의 칸을 덮는다고 보고 짠 테스트다" );

    uint64 serial = 0;
    SW_EXPECT_EQUAL( 0u, takeMeta( readback, serial ) );
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackWithMetaTest] 읽기 버퍼가 모두 쓰이는 중이면 요청이 false 이고, 요청 번호와 메타 칸은 그대로다
 * @details 변이: 진 요청이 번호를 쓰면 뒤 요청의 번호가 6 이 되어 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackWithMetaTest, RequestBeyondTheSlotsIsRejectedWithoutTakingASerial )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    MetaReadback             readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    for ( uint32 meta = 10; meta <= 40; meta += 10 )
    {
        SW_REQUIRE_TRUE( requestMeta( readback, commands, meta ) );
    }
    SW_EXPECT_FALSE( requestMeta( readback, commands, 50 ) );
    const vector<RHIFrameCompletionDelegate> listCompletion = RHIDeviceTestAccess::takeFrameCompletions( device );
    SW_REQUIRE_EQUAL( listCompletion.size(), static_cast<size_t>( AsyncBufferReadback::kSlotCount ) );

    uint64 serial = 0;
    listCompletion[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 10u, takeMeta( readback, serial ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), serial );
    SW_REQUIRE_TRUE( requestMeta( readback, commands, 60 ) );
    for ( size_t index = 1; index < listCompletion.size(); ++index )
    {
        listCompletion[index]( RHIFrameCompletion::Completed );
    }
    SW_EXPECT_EQUAL( 40u, takeMeta( readback, serial ) );
    RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 60u, takeMeta( readback, serial ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 5 ), serial );
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackWithMetaTest] 뒤 요청이 먼저 도착하면 그 메타를 주고, 늦게 온 앞 요청은 새 값으로 치지 않는다
 * @details 변이: 늦게 온 앞 요청이 가장 최근 값을 덮으면 마지막 가져오기가 10 을 내 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackWithMetaTest, OlderArrivalAfterNewerIsNotTaken )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    MetaReadback             readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    SW_REQUIRE_TRUE( requestMeta( readback, commands, 10 ) );
    SW_REQUIRE_TRUE( requestMeta( readback, commands, 20 ) );
    const vector<RHIFrameCompletionDelegate> listCompletion = RHIDeviceTestAccess::takeFrameCompletions( device );
    SW_REQUIRE_EQUAL( listCompletion.size(), static_cast<size_t>( 2 ) );

    uint64 serial = 0;
    listCompletion[1]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 20u, takeMeta( readback, serial ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 2 ), serial );
    listCompletion[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 0u, takeMeta( readback, serial ) );
    readback.shutdown();
}

/**
 * @brief [AsyncBufferReadbackWithMetaTest] `discardPending` 앞의 요청은 도착해도 받지 않고, 뒤 요청은 받는다
 * @details 변이: 버리지 않으면 첫 가져오기가 10 을 내 진다.
 */
SW_TEST_CASE( AsyncBufferReadbackWithMetaTest, DiscardPendingDropsEarlierRequests )
{
    test::FakeRHIDevice      device;
    test::FakeRHICommandList commands{ 0 };
    MetaReadback             readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 4, 1 ) );
    SW_REQUIRE_TRUE( requestMeta( readback, commands, 10 ) );
    readback.discardPending();

    uint64 serial = 0;
    RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 0u, takeMeta( readback, serial ) );
    SW_REQUIRE_TRUE( requestMeta( readback, commands, 20 ) );
    RHIDeviceTestAccess::takeFrameCompletions( device )[0]( RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 20u, takeMeta( readback, serial ) );
    readback.shutdown();
}

SW_TEST_FILE_END()
