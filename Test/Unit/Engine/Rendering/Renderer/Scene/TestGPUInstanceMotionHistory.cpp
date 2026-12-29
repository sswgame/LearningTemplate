// GPUInstanceMotionHistoryTest — 화면 속도의 지난 위치 기록(렌더 쪽): 인스턴스 월드 행렬(처음 · 순간이동 · 기록 없음, 멈추면 지난 것 = 이번 것)과 스킨 결과의 두 벌(nogpu).
#include "pch.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceMotionHistory.h"
#include "Engine/Rendering/Renderer/Scene/GPUDeformPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestInstance.h"

namespace sw
{
    /** @struct GPUInstanceMotionHistoryTestAccess @brief `GPUInstanceMotionHistory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUInstanceMotionHistoryTestAccess
    {
        static bool isNoHistory( const float4x4& previousWorld ) { return previousWorld._44 == 0.0f; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGPUInstanceMotionHistory )

using namespace sw;

namespace
{
    struct MotionHistoryTestUtil
    {
        /** @brief 열쇠 @p key 로 x 축 @p x 에 놓인 인스턴스입니다. */
        static GPUInstance makeInstance( uint64 key, float32 x )
        {
            GPUInstance instance = test::GPUTestInstance::makeAt( x );
            instance.setMotionKey( key );
            return instance;
        }

        /** @brief 칸 순 사본(`GPUSceneSlotBuffer`)이 바뀐 칸을 넘기는 것까지 한 프레임입니다. */
        static bool update( GPUInstanceMotionHistory& history, GPUSceneSlotBuffer& slots, const vector<GPUInstance>& instances )
        {
            vector<uint32> changedList;
            slots.apply( instances, {}, true );
            slots.takeChangedSlots( changedList );
            history.update( slots.getSlots(), changedList );
            return history.hasObjectMotion(); // 기다린다
        }
    };
} // namespace

/** @brief [GPUInstanceMotionHistoryTest] 첫 프레임은 기록이 없고, 다음 프레임부터 지난번 그린 행렬을 낸다. 멈추면 지난 것이 이번 것이라 움직임이 없다 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, FirstFrameHasNoHistoryThenFollows )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    const vector<float4x4>&  previousList = history.getPreviousWorlds();
    vector<GPUInstance>      instances{ Util::makeInstance( 7u << 16, 1.0f ) };

    SW_EXPECT_FALSE( Util::update( history, slots, instances ) ); // 처음 — 비교할 것이 없다
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( previousList.size() ) );
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[0] ) );

    instances[0]._world._41 = 3.0f; // 움직였다
    SW_EXPECT_TRUE( Util::update( history, slots, instances ) );
    SW_EXPECT_FALSE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[0] ) );
    SW_EXPECT_NEAR( 1.0f, previousList[0]._41, 1.0e-6f );

    // 멈췄다 — 지난 것(3)이 이번 것과 같아 움직임이 없다. 게임 스레드가 다시 싣지 않은 같은 배열이어도 기록은 나아간다.
    SW_EXPECT_FALSE( Util::update( history, slots, instances ) );
    SW_EXPECT_NEAR( 3.0f, previousList[0]._41, 1.0e-6f );
}

/**
 * @brief [GPUInstanceMotionHistoryTest] 물체가 움직였는지는 스냅샷을 받은 자리에서 그 프레임 값으로 정해진다 — 패스 고르기(모션 블러)가 업로드 앞에서 읽는다
 * @details 변이: 업로드에서 정하면 움직이기 시작한 프레임의 고르기가 지난 프레임 값(멈춤)을 읽는다.
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, SceneKnowsMotionWhenSnapshotIsApplied )
{
    using Util = MotionHistoryTestUtil;
    GPUScene   scene;
    uint64     exportSerial{ 0 };
    const auto applyAt = [&]( float32 x )
    {
        GPUSceneSnapshot snapshot{};
        snapshot._pInstances = make_shared<const vector<GPUInstance>>( vector<GPUInstance>{ Util::makeInstance( 7u << 16, x ) } );
        snapshot._exportSerial  = ++exportSerial;
        scene.applyCPUSnapshot( snapshot );
        return scene.hasObjectMotion();
    };
    SW_EXPECT_FALSE( applyAt( 1.0f ) ); // 처음 — 비교할 것이 없다
    SW_EXPECT_TRUE( applyAt( 3.0f ) );  // 움직이기 시작한 그 프레임
    SW_EXPECT_FALSE( applyAt( 3.0f ) ); // 멈춘 그 프레임
}

/** @brief [GPUInstanceMotionHistoryTest] 순간이동은 열쇠의 차례를 바꾼다 — 바뀐 열쇠는 기록이 없어 긴 속도가 생기지 않는다 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, TeleportResetsHistory )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    const vector<float4x4>&  previousList = history.getPreviousWorlds();
    vector<GPUInstance>      instances{ Util::makeInstance( ( 9u << 16 ) | 0u, 0.0f ) };
    (void)Util::update( history, slots, instances );
    instances[0] = Util::makeInstance( ( 9u << 16 ) | 1u, 500.0f ); // 같은 컴포넌트, 다음 차례
    SW_EXPECT_FALSE( Util::update( history, slots, instances ) );
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[0] ) );
    instances[0] = Util::makeInstance( ( 9u << 16 ) | 0u, 1.0f ); // 옛 차례로 돌아와도 그리지 않은 프레임이 있었다 — 기록이 없다
    (void)Util::update( history, slots, instances );
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[0] ) );
}

/** @brief [GPUInstanceMotionHistoryTest] 열쇠 0(인스턴스 배치 항목) · GPU 회전 인스턴스는 늘 기록이 없고, 그리지 않은 프레임 뒤에 다시 보인 물체도 기록이 없다 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, UntrackedAndReappearingInstancesHaveNoHistory )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    const vector<float4x4>&  previousList = history.getPreviousWorlds();
    GPUInstance              spinning     = Util::makeInstance( 5u << 16, 0.0f );
    spinning._spinSeed                    = 42u;
    vector<GPUInstance> instances{ Util::makeInstance( 0u, 0.0f ), spinning, Util::makeInstance( 6u << 16, 0.0f ) };
    (void)Util::update( history, slots, instances );
    instances[0]._world._41 = 1.0f;
    instances[1]._world._41 = 1.0f;
    SW_EXPECT_FALSE( Util::update( history, slots, instances ) ); // 기록 있는 셋째는 멈춰 있다
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[0] ) );
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[1] ) );
    SW_EXPECT_FALSE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[2] ) );

    // 셋째를 한 프레임 그리지 않았다가 다른 자리에 다시 그린다 — 오래된 행렬로 긴 속도를 내지 않는다.
    vector<GPUInstance> withoutList{ instances[0], instances[1] };
    (void)Util::update( history, slots, withoutList );
    instances[2]._world._41 = 100.0f;
    (void)Util::update( history, slots, instances );
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[2] ) );

    history.reset();
    SW_EXPECT_TRUE( history.getPreviousWorlds().empty() );
}

/** @brief [GPUInstanceMotionHistoryTest] 기록은 인스턴스 번호가 아니라 열쇠로 찾는다 — 배치를 다시 나눠 순서가 바뀌어도 지난 행렬이 제 물체를 따라간다 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, HistoryFollowsKeysNotSlots )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    const vector<float4x4>&  previousList = history.getPreviousWorlds();
    vector<GPUInstance>      instances{ Util::makeInstance( 1u << 16, 10.0f ), Util::makeInstance( 2u << 16, 20.0f ) };
    (void)Util::update( history, slots, instances );
    vector<GPUInstance> swappedList{ Util::makeInstance( 2u << 16, 21.0f ), Util::makeInstance( 1u << 16, 11.0f ) };
    SW_EXPECT_TRUE( Util::update( history, slots, swappedList ) );
    SW_EXPECT_NEAR( 20.0f, previousList[0]._41, 1.0e-6f );
    SW_EXPECT_NEAR( 10.0f, previousList[1]._41, 1.0e-6f );
}

/**
 * @brief [GPUInstanceMotionHistoryTest] 열쇠가 그대로인 칸과 칸을 바꾼 열쇠가 한 프레임에 섞여도 저마다 제 지난 행렬을 받는다
 * @details 변이: 열쇠가 같은 칸이 덮은 뒤의 행렬을 읽거나, 옮긴 열쇠를 해시에서 찾지 않으면 진다.
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, KeptAndMovedKeysInOneFrame )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    const vector<float4x4>&  previousList = history.getPreviousWorlds();
    vector<GPUInstance>      instances{ Util::makeInstance( 1u << 16, 1.0f ), Util::makeInstance( 2u << 16, 2.0f ), Util::makeInstance( 3u << 16, 3.0f ) };
    (void)Util::update( history, slots, instances );

    instances = { Util::makeInstance( 2u << 16, 20.0f ), Util::makeInstance( 1u << 16, 10.0f ), Util::makeInstance( 3u << 16, 30.0f ) };
    SW_EXPECT_TRUE( Util::update( history, slots, instances ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( previousList.size() ) );
    SW_EXPECT_NEAR( 2.0f, previousList[0]._41, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, previousList[1]._41, 1.0e-6f );
    SW_EXPECT_NEAR( 3.0f, previousList[2]._41, 1.0e-6f );
}

/**
 * @brief [GPUInstanceMotionHistoryTest] 같은 칸을 다른 물체가 받으면 지난 월드 행렬을 이어받지 않는다 — 칸 순 버퍼에서 칸 번호로 읽어도 새 물체는 기록이 없다
 * @details 인스턴스 버퍼가 칸 순이라 지난 행렬 버퍼도 칸 순이다(binding.hlsli `InstanceData::loadPreviousWorld` 가 칸 번호로 읽는다). 지운 물체의 칸을 같은 프레임에 다른 물체가 받아도
 *          기록은 열쇠로 찾으므로 새 열쇠는 기록 없음이다 — 지운 물체의 위치에서 긴 속도가 생기지 않는다. 옆 칸의 기록은 그대로다.
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, ReusedSlotDoesNotInheritHistory )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    const vector<float4x4>&  previousList = history.getPreviousWorlds();
    vector<GPUInstance>      slotList{ Util::makeInstance( 3u << 16, 0.0f ), Util::makeInstance( 4u << 16, 50.0f ) };
    (void)Util::update( history, slots, slotList );
    slotList[0]._world._41 = 1.0f;                                  // 칸 0 은 같은 물체가 움직였다
    slotList[1]            = Util::makeInstance( 8u << 16, 51.0f ); // 칸 1 은 지우고 다른 물체가 받았다
    SW_EXPECT_TRUE( Util::update( history, slots, slotList ) );
    SW_EXPECT_NEAR( 0.0f, previousList[0]._41, 1.0e-6f );
    SW_EXPECT_TRUE( GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[1] ) );
}

/**
 * @brief [GPUInstanceMotionHistoryTest] 올릴 칸은 움직인 칸과 막 멈춘 칸뿐이다 — 인스턴스 수와 무관하고, 멈춘 다음 프레임에는 없다
 * @details 변이: 멈춘 칸을 맞추지 않으면 둘째 프레임의 수가, 모든 칸을 다시 적으면 첫 수가 진다.
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, UploadsOnlyMovedAndSettledSlots )
{
    using Util = MotionHistoryTestUtil;
    GPUInstanceMotionHistory history;
    GPUSceneSlotBuffer       slots;
    vector<GPUInstance>      instances;
    for ( uint32 index = 0; index < 100; ++index )
    {
        instances.push_back( Util::makeInstance( static_cast<uint64>( index + 1 ) << 16, static_cast<float32>( index ) ) );
    }
    (void)Util::update( history, slots, instances );
    (void)Util::update( history, slots, instances ); // 기록 없음 → 이번 행렬
    history.getDirtySlots().clear();

    instances[40]._world._41 += 1.0f;
    SW_EXPECT_TRUE( Util::update( history, slots, instances ) );
    SW_EXPECT_EQUAL( 0u, history.getDirtySlots().getCount() ); // 지난 행렬은 어제 것 그대로다 — 이번 행렬만 바뀌었다
    instances[40]._world._41 += 1.0f;
    SW_EXPECT_TRUE( Util::update( history, slots, instances ) );
    SW_EXPECT_EQUAL( 1u, history.getDirtySlots().getCount() );
    history.getDirtySlots().clear();
    SW_EXPECT_FALSE( Util::update( history, slots, instances ) ); // 멈췄다 — 그 칸만 맞춘다
    SW_EXPECT_EQUAL( 1u, history.getDirtySlots().getCount() );
    history.getDirtySlots().clear();
    SW_EXPECT_FALSE( Util::update( history, slots, instances ) );
    SW_EXPECT_EQUAL( 0u, history.getDirtySlots().getCount() );
}

/**
 * @brief [GPUInstanceMotionHistoryTest] 병렬로 나뉘는 칸 수에서도 지난 행렬은 "지난 프레임에 그 열쇠가 그려진 행렬" 이고, 올릴 칸만 올려도 셰이더 쪽 사본이 같다
 * @details 칸 옮김 · 순간이동 · 열쇠 0 · 멈춤 · 줄고 늘기를 섞은 프레임을 직렬 기준(열쇠 → 지난 행렬)과 견준다.
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, ParallelSizedFramesMatchPerKeyReference )
{
    using Util = MotionHistoryTestUtil;
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 ); // 워커가 없으면 직렬끼리 견주게 된다
    constexpr uint32                kSlotCount = 20000u; // 움직이는 프레임의 바뀐 칸(약 6700)도 곧바로 나누는 문턱(4096) 이상
    GPUInstanceMotionHistory        history;
    GPUSceneSlotBuffer              slots;
    unordered_map<uint64, float4x4> drawnMap; // 직렬 기준: 지난 프레임에 그린 열쇠 → 행렬
    vector<float4x4>                uploadedList;
    vector<GPUInstance>             instances;
    for ( uint32 index = 0; index < kSlotCount; ++index )
    {
        instances.push_back( Util::makeInstance( index % 11u == 0u ? 0u : static_cast<uint64>( index + 1u ) << 16, static_cast<float32>( index ) ) );
    }

    for ( uint32 frame = 0; frame < 6u; ++frame )
    {
        if ( frame == 1u || frame == 2u )
        {
            for ( uint32 index = 0; index < kSlotCount; index += 3u )
            {
                instances[index]._world._41 += 1.0f;
            }
        }
        if ( frame == 2u )
        {
            for ( uint32 index = 1u; index + 1u < kSlotCount; index += 97u )
            {
                std::swap( instances[index], instances[index + 1u] ); // 칸을 옮긴 물체
            }
            for ( uint32 index = 5u; index < kSlotCount; index += 101u )
            {
                instances[index].setMotionKey( instances[index].getMotionKey() == 0u ? 0u : instances[index].getMotionKey() + 1u ); // 순간이동
            }
        }
        if ( frame == 4u )
            instances.resize( kSlotCount - 500u );
        if ( frame == 5u )
        {
            for ( uint32 index = static_cast<uint32>( instances.size() ); index < kSlotCount; ++index )
            {
                instances.push_back( Util::makeInstance( static_cast<uint64>( index + 1u ) << 16, 1.0f ) );
            }
        }

        const bool bMoved = Util::update( history, slots, instances );

        const vector<float4x4>& previousList = history.getPreviousWorlds();
        SW_REQUIRE_EQUAL( instances.size(), previousList.size() );
        bool   bExpectedMoved = false;
        uint32 wrongCount     = 0;
        for ( uint32 index = 0; index < instances.size(); ++index )
        {
            const uint64 key   = instances[index].getMotionKey();
            const auto   found = key != 0u ? drawnMap.find( key ) : drawnMap.end();
            if ( found == drawnMap.end() )
            {
                wrongCount += GPUInstanceMotionHistoryTestAccess::isNoHistory( previousList[index] ) ? 0u : 1u;
                continue;
            }
            wrongCount += Memory::compare( &found->second, &previousList[index], sizeof( float4x4 ) ) == 0 ? 0u : 1u;
            bExpectedMoved = bExpectedMoved || Memory::compare( &found->second, &instances[index]._world, sizeof( float4x4 ) ) != 0;
        }
        SW_EXPECT_EQUAL( 0u, wrongCount );
        SW_EXPECT_EQUAL( bExpectedMoved, bMoved );

        // 올릴 칸만 사본에 옮기면 전체와 같아야 한다.
        vector<GPUInstanceDirtyRange> runs;
        uploadedList.resize( previousList.size() );
        if ( history.getDirtySlots().collectRuns( runs ) )
        {
            for ( const GPUInstanceDirtyRange& run : runs )
            {
                Memory::copy( uploadedList.data() + run._start, previousList.data() + run._start, run._count * sizeof( float4x4 ) );
            }
        }
        else
        {
            uploadedList = previousList;
        }
        history.getDirtySlots().clear();
        SW_EXPECT_EQUAL( 0, Memory::compare( uploadedList.data(), previousList.data(), previousList.size() * sizeof( float4x4 ) ) );

        drawnMap.clear();
        for ( const GPUInstance& instance : instances )
        {
            if ( instance.getMotionKey() != 0u )
                drawnMap.insert_or_assign( instance.getMotionKey(), instance._world );
        }
    }
}

/**
 * @brief [GPUInstanceMotionHistoryTest] `update` 는 워커에서 돌고, 결과를 읽는 · 버리는 함수가 스스로 기다린다
 * @details 변이: 접근자가 기다리지 않으면 덜 끝난 올릴 칸 수를 읽고, 다음 `applyCPUSnapshot` 이 기다리지 않으면 도는 계산이 읽는 칸 순 사본을 덮는다.
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, AccessorsJoinTheLaunchedUpdate )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 그 자리에서 돌아, 기다림이 없어도 통과한다
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 );
    using Util                  = MotionHistoryTestUtil;
    constexpr uint32 kSlotCount = 20000u;
    vector<GPUInstance> instances;
    for ( uint32 index = 0; index < kSlotCount; ++index )
    {
        instances.push_back( Util::makeInstance( static_cast<uint64>( index + 1u ) << 16, static_cast<float32>( index ) ) );
    }

    GPUInstanceMotionHistory history;
    const vector<uint32>     noChanges;
    history.update( instances, noChanges );
    SW_EXPECT_EQUAL( kSlotCount, history.getDirtySlots().getCount() ); // 띄우자마자 읽는다 — 새 칸 전부
    history.update( instances, noChanges );
    SW_EXPECT_EQUAL( static_cast<size_t>( kSlotCount ), history.getPreviousWorlds().size() );
    history.update( instances, noChanges );
    history.reset();
    SW_EXPECT_TRUE( history.getPreviousWorlds().empty() );
    SW_EXPECT_FALSE( history.hasObjectMotion() );

    // 읽지 않고 스냅샷을 잇달아 받는다 — 받는 쪽이 앞 계산을 기다린 뒤 칸 순 사본을 고친다.
    GPUScene scene;
    uint64   exportSerial{ 0 };
    for ( uint32 frame = 0; frame < 4u; ++frame )
    {
        for ( GPUInstance& instance : instances )
        {
            instance._world._41 += 1.0f;
        }
        GPUSceneSnapshot snapshot{};
        snapshot._pInstances = make_shared<const vector<GPUInstance>>( instances );
        snapshot._exportSerial  = ++exportSerial;
        scene.applyCPUSnapshot( snapshot );
    }
    SW_EXPECT_TRUE( scene.hasObjectMotion() );

    history.update( instances, noChanges ); // 띄운 채 소멸한다 — 소멸이 기다린다
}

/**
 * @brief [GPUInstanceMotionHistoryTest] 스킨 결과의 지난 벌은 배치가 그대로이고 지난 프레임에 디스패치했을 때만 믿는다 — 첫 프레임 · 디스패치 없는 프레임 뒤는 기록 없음이고 벌은 프레임마다 바뀐다
 */
SW_TEST_CASE( GPUInstanceMotionHistoryTest, SkinResultHistorySwapsHalves )
{
    GPUDeformPool pool; // 디바이스 없이 장부만 본다(스킨 정점이 없어 벌의 이동은 0 이고 유효 여부만 갈린다)
    pool.advanceSkinHistory();
    SW_EXPECT_EQUAL( kInvalidPoolBase, pool.getSkinPreviousShift() ); // 처음 — 배치가 막 생겼다
    pool.markSkinDispatched();
    pool.advanceSkinHistory();
    SW_EXPECT_TRUE( pool.getSkinPreviousShift() != kInvalidPoolBase ); // 지난 프레임에 쓴 벌이 지난 위치다
    pool.advanceSkinHistory();                                                       // 이번 프레임은 디스패치하지 않았다
    SW_EXPECT_EQUAL( kInvalidPoolBase, pool.getSkinPreviousShift() );
    pool.markSkinDispatched();
    pool.advanceSkinHistory();
    SW_EXPECT_TRUE( pool.getSkinPreviousShift() != kInvalidPoolBase );
    pool.release( nullptr ); // 비우면 배치가 바뀐 것이다
    pool.markSkinDispatched();
    pool.advanceSkinHistory();
    SW_EXPECT_EQUAL( kInvalidPoolBase, pool.getSkinPreviousShift() );
}

SW_TEST_FILE_END()
