#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"

SW_TEST_FILE_BEGIN( TestReplicationDormancy )

// 복제 휴면 — 판이 오르지 않은 복제 객체는 연결마다의 평가에서 빠지고(평가 수가 깨어 있는 수에 비례), 받는 쪽에는 그대로 남으며, 바뀌면 깨어 다음 스냅샷에 실린다.

using namespace sw;

namespace
{
    /** @brief 평가 횟수를 세는 정책입니다 — 모두 관련, 우선도 1. 작업 스레드를 쓰지 않는 서버에서만 쓴다(세는 칸이 공유된다). */
    class DormancyCountingPolicy final : public IReplicationPolicy
    {
    public:
        mutable size_t _evaluateCount{ 0 }; // 테스트 계측 — 한 스레드에서만 부른다

        bool evaluateNetObject( int32 connectionID, const NetObjectState& netObject, float32& outPriority ) const override
        {
            (void)connectionID;
            (void)netObject;
            ++_evaluateCount;
            outPriority = 1.0f;
            return true;
        }
    };

    /** @brief 서버 하나(휴면 문턱 4 틱)와 클라이언트 하나를 루프백으로 잇습니다. 복제 객체 1~100 중 1~5 만 틱마다 바뀐다. */
    struct ReplicationDormancyTestFixture : test::ReplicationTestFixture
    {
        static constexpr uint32 kNetObjectCount = 100;
        static constexpr uint32 kChangedCount   = 5;

        DormancyCountingPolicy _policy;

        ReplicationDormancyTestFixture()
            : ReplicationTestFixture{ 13u, 4500, 4600 }
        {
            ReplicationServerDesc serverSettings;
            serverSettings._dormancyTicks = 4;
            SW_EXPECT_TRUE( _server.initialize( &_cluster.getServer(), serverSettings, &_policy ) ); // 아직 아무것도 보내지 않았다 — 기본 설정을 갈아 끼운다
        }

        /** @brief 틱 하나를 싣고 보내 닿게 합니다. @p wokenNetObjectID 가 0 이 아니면 그 복제 객체의 값도 이번 틱에 바꾼다. @return 이번 틱의 평가 횟수 */
        size_t sendTick( uint32 tick, uint32 wokenNetObjectID )
        {
            _server.beginTick( tick );
            for ( uint32 netObjectID = 1; netObjectID <= kNetObjectCount; ++netObjectID )
            {
                const bool  bChanged = netObjectID <= kChangedCount || netObjectID == wokenNetObjectID;
                const uint8 value    = static_cast<uint8>( bChanged ? tick : netObjectID );
                _server.setNetObject( netObjectID, test::ReplicationTestTypeTable::get<test::FirstTestNetType>(), vector<uint8>{ value, static_cast<uint8>( netObjectID ) } );
            }
            _server.endTick();
            const size_t before = _policy._evaluateCount;
            _server.sendSnapshots();
            const size_t evaluated = _policy._evaluateCount - before;
            pollUntilDelivered();
            return evaluated;
        }
    };
} // namespace

/** @brief [ReplicationDormancyTest] 안 바뀐 복제 객체는 문턱 뒤 휴면에 들어 평가가 깨어 있는 수만큼이 되고, 받는 쪽에서는 지워지지 않는다. */
SW_TEST_CASE( ReplicationDormancyTest, QuietNetObjectsLeaveEvaluationButStayOnClient )
{
    ReplicationDormancyTestFixture fixture;
    SW_EXPECT_EQUAL( size_t{ ReplicationDormancyTestFixture::kNetObjectCount }, fixture.sendTick( 1, 0 ) ); // 새 연결의 첫 스냅샷은 전부 평가한다
    size_t lastEvaluated = 0;
    for ( uint32 tick = 2; tick <= 10; ++tick )
    {
        lastEvaluated = fixture.sendTick( tick, 0 );
    }
    SW_EXPECT_EQUAL( size_t{ ReplicationDormancyTestFixture::kChangedCount }, lastEvaluated ); // 연결당 평가 수 = 깨어 있는(바뀐) 수(전체 100 이 아니다)
    const NetSnapshot* pLatest = fixture._client.getLatest();
    SW_REQUIRE_NOT_NULL( pLatest );
    SW_EXPECT_EQUAL( size_t{ ReplicationDormancyTestFixture::kNetObjectCount }, pLatest->_listNetObject.size() ); // 휴면 복제 객체는 받는 쪽 기준에 그대로 있다
}

/** @brief [ReplicationDormancyTest] 휴면 복제 객체는 상태를 쓰는 창구(`setNetObject` → `endTick` 의 판 오름)만으로 깨어 그 틱 스냅샷에 실린다. */
SW_TEST_CASE( ReplicationDormancyTest, ChangedNetObjectWakesAndIsSentNextSnapshot )
{
    ReplicationDormancyTestFixture fixture;
    for ( uint32 tick = 1; tick <= 10; ++tick )
    {
        (void)fixture.sendTick( tick, 0 );
    }
    const size_t evaluated = fixture.sendTick( 11, 50 ); // 휴면이던 50 이 바뀐다 — 깨우는 호출은 없다
    SW_EXPECT_EQUAL( size_t{ ReplicationDormancyTestFixture::kChangedCount + 1 }, evaluated );
    const NetSnapshot* pLatest = fixture._client.getLatest();
    SW_REQUIRE_NOT_NULL( pLatest );
    SW_EXPECT_EQUAL( uint32{ 11 }, pLatest->_tick );
    const NetObjectState* pWoken = pLatest->findNetObject( 50 );
    SW_REQUIRE_NOT_NULL( pWoken );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pWoken->_buffer.size() );
    SW_EXPECT_EQUAL( uint8{ 11 }, pWoken->_buffer[0] );
    SW_EXPECT_EQUAL( size_t{ ReplicationDormancyTestFixture::kNetObjectCount }, pLatest->_listNetObject.size() );
}

SW_TEST_FILE_END()
