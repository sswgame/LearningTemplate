#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/AABB.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPrimitiveRegistry )

using namespace sw;

namespace
{
    /** @struct PrimitiveRegistryTestAccess @brief `PrimitiveRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PrimitiveRegistryTestAccess
    {
        static constexpr const utf8* kGetSlotCount = "getSlotCount";

        static uint32 getSlotCount( const PrimitiveRegistry& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetSlotCount ); }
    };
} // namespace

// PrimitiveRegistryTest — 프리미티브 레지스트리의 인스턴스 배치 등록 · 해제, 고정 칸 · 프리리스트, 더티 칸만으로 따라간 사본이 전체 다시 읽기와 같은지(GPUScene 부분 수집의 전제).

namespace
{
    struct PrimitiveRegistryTestInternal
    {
        /** @brief 배치 하나의 항목 수입니다(1 ~ 19 개 — 평균 10 개라 배치 천 개가 항목 약 1 만 개다). */
        static uint32 getEntryCountOf( uint32 batchIndex ) { return 1u + batchIndex % 19u; }

        /** @brief 이 번호의 배치를 지우는지 정합니다(셋 중 하나와 100 ~ 199 번 연속 구간). */
        static bool isRemoved( uint32 batchIndex ) { return batchIndex % 3u == 0u || ( 100u <= batchIndex && batchIndex < 200u ); }

        /** @brief 남은 배치마다 첫 자리가 유효하고 항목 목록이 그 배치를 가리키며, 빈 항목이 아닌 것은 모두 남은 배치의 것인지 확인합니다. */
        static bool isConsistent( const PrimitiveRegistry& registry, const vector<unique_ptr<MeshInstanceBatch>>& listBatch )
        {
            const vector<PrimitiveInstanceEntry>& listEntry = registry.getInstanceEntries();
            uint32                                expected  = 0;
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : listBatch )
            {
                if ( pBatch->isRegistered() == false )
                    continue;
                expected += pBatch->getCount();
                for ( uint32 index = 0; index < pBatch->getCount(); ++index )
                {
                    const uint32 slot = pBatch->getFirstEntrySlot() + index;
                    if ( slot >= listEntry.size() )
                        return false;
                    const bool bPointsHere = listEntry[slot]._pBatch == pBatch.get() && listEntry[slot]._index == index;
                    if ( bPointsHere == false )
                        return false;
                }
            }
            uint32 liveEntryCount = 0;
            for ( const PrimitiveInstanceEntry& entry : listEntry )
            {
                liveEntryCount += entry._pBatch != nullptr ? 1u : 0u;
            }
            return expected == liveEntryCount;
        }
    };

    /** @brief 칸 하나의 내용(어느 배치의 몇 번 항목인지, 빈 칸이면 널)입니다 — GPUScene 후보의 대역이다. */
    struct SlotContent
    {
        const MeshInstanceBatch* _pBatch{ nullptr };
        uint32                   _index{ 0 };
        bool                     operator==( const SlotContent& other ) const { return _pBatch == other._pBatch && _index == other._index; }
    };

    /** @brief 레지스트리를 칸마다 처음부터 읽은 표입니다(전체 수집의 대역). */
    vector<SlotContent> readAllSlots( const PrimitiveRegistry& registry )
    {
        const uint32        meshRegion = static_cast<uint32>( registry.getAll().size() );
        vector<SlotContent> listContent( PrimitiveRegistryTestAccess::getSlotCount( registry ) );
        for ( size_t entryIndex = 0; entryIndex < registry.getInstanceEntries().size(); ++entryIndex )
        {
            const PrimitiveInstanceEntry& entry  = registry.getInstanceEntries()[entryIndex];
            listContent[meshRegion + entryIndex] = SlotContent{ entry._pBatch, entry._index };
        }
        return listContent;
    }

    /**
     * @brief 대기 함수가 받는 컴포넌트 자리에 세우는 기록입니다. 함수는 컴포넌트 멤버를 읽지 않고 이 기록으로만 쓴다(주소만 빌린다).
     */
    struct WaiterTestItem
    {
        PrimitiveRegistry* _pRegistry{ nullptr };
        uint32             _callCount{ 0 };
    };

    Component* asComponent( WaiterTestItem& testItem )
    {
        return reinterpret_cast<Component*>( &testItem );
    }

    /** @brief 자기를 빼고 다 받았다고 답합니다(함수 안에서 자기 컴포넌트를 내리는 경우). */
    bool removeSelfAndFinish( Component& component, GameSeconds /*deltaTime*/ )
    {
        WaiterTestItem& testItem = reinterpret_cast<WaiterTestItem&>( component );
        ++testItem._callCount;
        testItem._pRegistry->removeAssetWaiter( &component );
        return false;
    }

    /** @brief 부른 수만 세고 계속 기다립니다. */
    bool countAndKeepWaiting( Component& component, GameSeconds /*deltaTime*/ )
    {
        ++reinterpret_cast<WaiterTestItem&>( component )._callCount;
        return true;
    }

    /** @brief 메시 등장 램프 하나를 받은 경과만큼 나아가는 대기자입니다(`MeshComponent::advanceFade` 의 램프 걸음). */
    bool stepRamp( Component& component, GameSeconds deltaTime )
    {
        return reinterpret_cast<MeshComponent::FadeRamp&>( component ).step( deltaTime.count() );
    }
} // namespace

/**
 * @brief [PrimitiveRegistryTest] 배치 여럿을 한 번에 지운 결과가 하나씩 지운 결과와 같다 (배치 천 개, 항목 약 1 만 개)
 * @details 같은 모양의 두 레지스트리에 배치 천 개를 등록하고, 한쪽은 `removeInstanceBatches`(거꾸로 넘기고 널 · 두 번 넘긴 배치를 섞는다)로, 다른 쪽은 `removeInstanceBatch` 를
 *          하나씩 불러 지운다. 남은 배치의 첫 자리 · 항목 목록의 순서가 같아야 하고, 집합 세대는 일괄 해제에서 한 번만 오른다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, BulkBatchRemovalMatchesOneByOneRemoval )
{
    constexpr uint32                      kBatchCount = 1000;
    PrimitiveRegistry                     bulkRegistry;
    PrimitiveRegistry                     singleRegistry;
    vector<unique_ptr<MeshInstanceBatch>> listBulkBatch;
    vector<unique_ptr<MeshInstanceBatch>> listSingleBatch;
    for ( uint32 batchIndex = 0; batchIndex < kBatchCount; ++batchIndex )
    {
        listBulkBatch.push_back( make_unique<MeshInstanceBatch>( nullptr, nullptr, nullptr, PrimitiveRegistryTestInternal::getEntryCountOf( batchIndex ), ProcessorType::CPU ) );
        listSingleBatch.push_back( make_unique<MeshInstanceBatch>( nullptr, nullptr, nullptr, PrimitiveRegistryTestInternal::getEntryCountOf( batchIndex ), ProcessorType::CPU ) );
        bulkRegistry.addInstanceBatch( listBulkBatch.back().get() );
        singleRegistry.addInstanceBatch( listSingleBatch.back().get() );
    }
    SW_REQUIRE_TRUE( PrimitiveRegistryTestInternal::isConsistent( bulkRegistry, listBulkBatch ) );
    const uint32 entryTotal = PrimitiveRegistryTestAccess::getSlotCount( bulkRegistry );
    SW_EXPECT_TRUE( 5000u < entryTotal );

    vector<PrimitiveBatch*> listBulkRemoved;
    for ( uint32 batchIndex = kBatchCount; batchIndex > 0; --batchIndex )
    {
        if ( PrimitiveRegistryTestInternal::isRemoved( batchIndex - 1 ) )
            listBulkRemoved.push_back( listBulkBatch[batchIndex - 1].get() );
    }
    listBulkRemoved.push_back( nullptr );                // 널은 건너뛴다
    listBulkRemoved.push_back( listBulkBatch[0].get() ); // 두 번 넘긴 배치는 한 번만 지운다
    const uint64 generationBefore = bulkRegistry.getSetGeneration();
    bulkRegistry.removeInstanceBatches( listBulkRemoved );
    SW_EXPECT_EQUAL( generationBefore + 1, bulkRegistry.getSetGeneration() );
    for ( uint32 batchIndex = 0; batchIndex < kBatchCount; ++batchIndex )
    {
        if ( PrimitiveRegistryTestInternal::isRemoved( batchIndex ) )
            singleRegistry.removeInstanceBatch( listSingleBatch[batchIndex].get() );
    }

    SW_EXPECT_EQUAL( PrimitiveRegistryTestAccess::getSlotCount( singleRegistry ), PrimitiveRegistryTestAccess::getSlotCount( bulkRegistry ) );
    SW_EXPECT_TRUE( PrimitiveRegistryTestInternal::isConsistent( bulkRegistry, listBulkBatch ) );
    SW_EXPECT_TRUE( PrimitiveRegistryTestInternal::isConsistent( singleRegistry, listSingleBatch ) );
    bool bSameLayout = true;
    for ( uint32 batchIndex = 0; batchIndex < kBatchCount; ++batchIndex )
    {
        const bool bRemoved = PrimitiveRegistryTestInternal::isRemoved( batchIndex );
        bSameLayout         = bSameLayout && listBulkBatch[batchIndex]->isRegistered() == listSingleBatch[batchIndex]->isRegistered() &&
                      listBulkBatch[batchIndex]->isRegistered() == ( bRemoved == false );
        if ( bRemoved == false )
            bSameLayout = bSameLayout && listBulkBatch[batchIndex]->getFirstEntrySlot() == listSingleBatch[batchIndex]->getFirstEntrySlot();
    }
    SW_EXPECT_TRUE( bSameLayout );

    // 지운 배치는 다시 지워도 아무 일이 없고, 같은 레지스트리에 다시 등록할 수 있다. 다시 등록하면 비워 둔 자리(배치 0 의 옛 자리)를 쓰고 번호 공간은 늘지 않는다.
    const uint32 slotCount = PrimitiveRegistryTestAccess::getSlotCount( bulkRegistry );
    bulkRegistry.removeInstanceBatches( listBulkRemoved );
    SW_EXPECT_EQUAL( slotCount, PrimitiveRegistryTestAccess::getSlotCount( bulkRegistry ) );
    bulkRegistry.addInstanceBatch( listBulkBatch[0].get() );
    SW_EXPECT_TRUE( PrimitiveRegistryTestInternal::isConsistent( bulkRegistry, listBulkBatch ) );
    SW_EXPECT_EQUAL( slotCount, PrimitiveRegistryTestAccess::getSlotCount( bulkRegistry ) );
    SW_EXPECT_EQUAL( 0u, listBulkBatch[0]->getFirstEntrySlot() );
}

/**
 * @brief [PrimitiveRegistryTest] 메시 하나를 더하고 지워도 다른 메시의 칸 번호는 그대로이고, 지운 칸은 다음 등록이 다시 쓴다
 * @details 예전에는 지우기가 끝 칸을 그 자리로 옮기고(swap-and-pop) 집합 세대를 올려 GPUScene 이 모든 칸을 다시 모았다(감사 RN-6). 지금은 칸을 비워 프리리스트에 넣고
 *          그 칸만 더티로 올린다. 칸 배치 세대(`getLayoutGeneration`)는 영역을 늘릴 때만 오른다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, MeshSlotsStayFixedAndFreedSlotIsReused )
{
    GameObjectManager      manager;
    vector<GameObject*>    listObject;
    vector<MeshComponent*> listMesh;
    for ( uint32 meshIndex = 0; meshIndex < 4; ++meshIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "SlotMesh" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        listObject.push_back( pObject );
        listMesh.push_back( pMesh );
    }
    manager.mergePendingAdds();
    PrimitiveRegistry& registry = manager.getPrimitiveRegistry();
    vector<uint32>     listSlot;
    for ( const MeshComponent* pMesh : listMesh )
    {
        SW_REQUIRE_TRUE( pMesh->getPrimitiveIndex() != PrimitiveComponent::kInvalidPrimitiveIndex );
        listSlot.push_back( pMesh->getPrimitiveIndex() );
    }
    const uint64 layoutBefore = registry.getLayoutGeneration();
    // 칸마다 들어온 차례 — 칸을 다시 쓰면 그 칸만 바뀐다(칸에 묶인 GPU 상태가 지난 물체를 이어받지 않는 근거).
    const vector<uint32> listSerialBefore = registry.getPrimitiveSerials();
    vector<uint32>       listStateSlot;
    vector<uint32>       listTransformSlot;
    registry.consumeDirty( listStateSlot, listTransformSlot );

    // 아직 가져가지 않은 더티는 `bIncludePending` 으로만 보이고, 기록된 변경과 겹쳐도 칸마다 한 번이다.
    const uint64   changeBefore = registry.getMeshChangeGeneration();
    vector<uint32> listChanged;
    listMesh[2]->setVisible( false );
    SW_REQUIRE_TRUE( registry.collectMeshChanges( changeBefore, listChanged ) );
    SW_EXPECT_TRUE( listChanged.empty() );
    SW_REQUIRE_TRUE( registry.collectMeshChanges( changeBefore, listChanged, true ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listChanged.size() );
    SW_EXPECT_EQUAL( listSlot[2], listChanged[0] );
    registry.consumeDirty( listStateSlot, listTransformSlot );
    listMesh[2]->setVisible( true );
    SW_REQUIRE_TRUE( registry.collectMeshChanges( changeBefore, listChanged, true ) );
    SW_EXPECT_EQUAL( size_t( 1 ), listChanged.size() );
    registry.consumeDirty( listStateSlot, listTransformSlot );

    // 둘째를 지운다 — 나머지는 번호가 그대로이고, 지운 칸 하나만 더티다.
    const uint32 removedSlot = listSlot[1];
    manager.destroyGameObject( listObject[1] );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE( registry.getAll()[removedSlot] == nullptr );
    SW_EXPECT_EQUAL( listSlot[0], listMesh[0]->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( listSlot[2], listMesh[2]->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( listSlot[3], listMesh[3]->getPrimitiveIndex() );
    registry.consumeDirty( listStateSlot, listTransformSlot );
    bool bRemovedSlotDirty = false;
    bool bOtherSlotDirty   = false;
    for ( const uint32 slot : listStateSlot )
    {
        bRemovedSlotDirty = bRemovedSlotDirty || slot == removedSlot;
        bOtherSlotDirty   = bOtherSlotDirty || slot == listSlot[0] || slot == listSlot[2] || slot == listSlot[3];
    }
    SW_EXPECT_TRUE( bRemovedSlotDirty );
    SW_EXPECT_FALSE( bOtherSlotDirty ); // 남은 메시는 다시 모을 일이 없다

    // 새 메시는 비운 칸을 다시 쓴다. 칸 배치 세대는 그대로다(전체 수집 없음).
    GameObject* pAdded = manager.createGameObject( hashed_string( "SlotMeshAdded" ) );
    SW_REQUIRE_NOT_NULL( pAdded );
    MeshComponent* pAddedMesh = pAdded->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pAddedMesh );
    manager.mergePendingAdds();
    SW_EXPECT_EQUAL( removedSlot, pAddedMesh->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( listSlot[0], listMesh[0]->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( listSlot[3], listMesh[3]->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( layoutBefore, registry.getLayoutGeneration() );
    SW_EXPECT_TRUE( registry.getPrimitiveSerials()[removedSlot] != listSerialBefore[removedSlot] );
    SW_EXPECT_EQUAL( listSerialBefore[listSlot[0]], registry.getPrimitiveSerials()[listSlot[0]] );
    SW_EXPECT_EQUAL( listSerialBefore[listSlot[3]], registry.getPrimitiveSerials()[listSlot[3]] );
}

/**
 * @brief [PrimitiveRegistryTest] 칸 여럿(더티 워드 셋)에서 기록된 변경과 대기 중인 더티를 섞어도 모은 칸이 칸마다 하나씩 따진 목록과 같다(오름차순 · 겹침 없음 · 앞 결과가 남지 않음)
 * @details 변이: 모은 수만큼 줄이지 않으면(`resize( outCount )`) 크기가, 워드 경계를 잘못 잡으면 64 · 128 번 칸 둘레가 어긋난다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, MeshChangesMatchPerSlotCheckAcrossWords )
{
    constexpr uint32       kMeshCount = 150;
    GameObjectManager      manager;
    vector<MeshComponent*> listMesh;
    for ( uint32 meshIndex = 0; meshIndex < kMeshCount; ++meshIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "ChangeMesh" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        listMesh.push_back( pMesh );
    }
    manager.mergePendingAdds();
    PrimitiveRegistry& registry = manager.getPrimitiveRegistry();
    vector<uint32>     listStateSlot;
    vector<uint32>     listTransformSlot;
    registry.consumeDirty( listStateSlot, listTransformSlot );

    const uint32   slotCount = static_cast<uint32>( registry.getAll().size() );
    vector<uint32> listChanged;
    for ( uint32 round = 0; round < 4; ++round )
    {
        const uint64  changeBefore = registry.getMeshChangeGeneration();
        vector<uint8> listRecorded( slotCount, SW_FALSE );
        vector<uint8> listPending( slotCount, SW_FALSE );
        for ( uint32 meshIndex = 0; meshIndex < kMeshCount; meshIndex += 3 + round )
        {
            listMesh[meshIndex]->setVisible( listMesh[meshIndex]->isVisible() == false );
            listRecorded[listMesh[meshIndex]->getPrimitiveIndex()] = SW_TRUE;
        }
        registry.consumeDirty( listStateSlot, listTransformSlot );
        for ( uint32 meshIndex = 63; meshIndex < kMeshCount; meshIndex += 1 + round ) // 기록된 칸과 일부가 겹친다
        {
            listMesh[meshIndex]->setVisible( listMesh[meshIndex]->isVisible() == false );
            listPending[listMesh[meshIndex]->getPrimitiveIndex()] = SW_TRUE;
        }

        vector<uint32> listExpectedRecorded;
        vector<uint32> listExpectedAll;
        for ( uint32 slot = 0; slot < slotCount; ++slot )
        {
            if ( listRecorded[slot] == SW_TRUE )
                listExpectedRecorded.push_back( slot );
            if ( listRecorded[slot] == SW_TRUE || listPending[slot] == SW_TRUE )
                listExpectedAll.push_back( slot );
        }
        SW_REQUIRE_TRUE( registry.collectMeshChanges( changeBefore, listChanged, true ) );
        SW_EXPECT_TRUE( listExpectedAll == listChanged );
        SW_REQUIRE_TRUE( registry.collectMeshChanges( changeBefore, listChanged ) );
        SW_EXPECT_TRUE( listExpectedRecorded == listChanged );
        registry.consumeDirty( listStateSlot, listTransformSlot );
    }
}

/**
 * @brief [PrimitiveRegistryTest] 움직이기만 한 칸은 `collectMeshChanges` 에만 들고, 렌더 상태가 바뀌거나 순간이동한 칸은 `collectMeshStateChanges` 에도 든다(더티를 가져가기 전과 뒤 모두)
 * @details 변이: 움직임을 상태 변경으로 치면 움직인 칸 수만큼 컴포넌트를 다시 읽고(메시 LOD 사본), 순간이동을 빼면 그 프레임에 새로 고르지 않는다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, MeshStateChangesLeaveOutSlotsThatOnlyMoved )
{
    GameObjectManager      manager;
    vector<MeshComponent*> listMesh;
    for ( uint32 meshIndex = 0; meshIndex < 3; ++meshIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "StateMesh" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        listMesh.push_back( pMesh );
    }
    manager.mergePendingAdds();
    manager.flushSceneTransforms();
    PrimitiveRegistry& registry = manager.getPrimitiveRegistry();
    vector<uint32>     listStateSlot;
    vector<uint32>     listTransformSlot;
    registry.consumeDirty( listStateSlot, listTransformSlot );

    const uint64 changeBefore = registry.getMeshChangeGeneration();
    listMesh[0]->setWorldPosition( float3{ 1.0f, 0.0f, 0.0f } );
    listMesh[1]->setVisible( false );
    listMesh[2]->teleportTo( float3{ 2.0f, 0.0f, 0.0f } );
    manager.flushSceneTransforms();
    vector<uint32> listExpectedState{ listMesh[1]->getPrimitiveIndex(), listMesh[2]->getPrimitiveIndex() };
    VectorUtil::sort( listExpectedState );
    for ( const bool bConsumed : { false, true } )
    {
        if ( bConsumed )
            registry.consumeDirty( listStateSlot, listTransformSlot );
        vector<uint32> listChanged;
        SW_REQUIRE_TRUE( registry.collectMeshChanges( changeBefore, listChanged, true ) );
        SW_EXPECT_EQUAL( size_t( 3 ), listChanged.size() );
        SW_REQUIRE_TRUE( registry.collectMeshStateChanges( changeBefore, listChanged ) );
        SW_EXPECT_TRUE( listExpectedState == listChanged );
    }
}

/**
 * @brief [PrimitiveRegistryTest] 지운 배치의 항목 칸을 다른 배치가 받으면 그 칸들의 차례가 바뀌고, 다른 배치의 차례는 그대로다
 * @details 칸 순 GPUScene 의 칸 상태(인스턴스 LOD 전환)는 차례가 다르면 처음부터 한다(gpu_cull.hlsl) — 같은 칸에 같은 메시가 다시 와도 지난 물체의 전환을 이어받지 않는다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, ReusedEntrySlotGetsNewSerial )
{
    PrimitiveRegistry                     registry;
    vector<unique_ptr<MeshInstanceBatch>> listBatch;
    for ( uint32 batchIndex = 0; batchIndex < 3; ++batchIndex )
    {
        listBatch.push_back( make_unique<MeshInstanceBatch>( nullptr, nullptr, nullptr, 4u, ProcessorType::CPU ) );
    }
    registry.addInstanceBatch( listBatch[0].get() );
    registry.addInstanceBatch( listBatch[1].get() );
    const uint32 firstOfRemoved = listBatch[0]->getFirstEntrySlot();
    const uint32 serialBefore   = registry.getInstanceEntries()[firstOfRemoved]._serial;
    const uint32 otherSerial    = registry.getInstanceEntries()[listBatch[1]->getFirstEntrySlot()]._serial;

    registry.removeInstanceBatch( listBatch[0].get() );
    registry.addInstanceBatch( listBatch[2].get() ); // 같은 크기 — 비운 구간을 받는다
    SW_REQUIRE_EQUAL( firstOfRemoved, listBatch[2]->getFirstEntrySlot() );
    SW_EXPECT_TRUE( registry.getInstanceEntries()[firstOfRemoved]._serial != serialBefore );
    SW_EXPECT_EQUAL( otherSerial, registry.getInstanceEntries()[listBatch[1]->getFirstEntrySlot()]._serial );
}

/**
 * @brief [PrimitiveRegistryTest] 더티 칸만 다시 읽어 따라간 표가 프레임마다 처음부터 읽은 표와 같다 (배치를 더하고 지우기를 섞은 200 프레임)
 * @details GPUScene 부분 수집의 전제다 — 후보 번호가 칸 번호이고 빌더는 더티 칸만 다시 채우므로, 레지스트리가 바뀐 칸을 빠짐없이 더티로 올리면 두 길의 결과가 같다.
 *          칸 배치 세대가 오른 프레임(영역 늘리기)만 처음부터 다시 읽는다(빌더의 전체 수집과 같다). 지운 배치의 자리를 다음 배치가 다시 쓰는 것도 본다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, DirtySlotTrackingMatchesFullReread )
{
    constexpr uint32                      kBatchCount = 64;
    PrimitiveRegistry                     registry;
    vector<unique_ptr<MeshInstanceBatch>> listBatch;
    for ( uint32 batchIndex = 0; batchIndex < kBatchCount; ++batchIndex )
    {
        listBatch.push_back( make_unique<MeshInstanceBatch>( nullptr, nullptr, nullptr, PrimitiveRegistryTestInternal::getEntryCountOf( batchIndex ), ProcessorType::CPU ) );
    }

    vector<SlotContent> listTracked;
    uint64              trackedLayout = 0;
    vector<uint32>      listStateSlot;
    vector<uint32>      listTransformSlot;
    uint32              random      = 12345u;
    uint32              reuseCount  = 0;
    bool                bAllMatched = true;
    for ( uint32 frame = 0; frame < 200; ++frame )
    {
        // 프레임마다 배치 몇 개를 넣거나 뺀다(결정적 의사 난수).
        for ( uint32 step = 0; step < 3; ++step )
        {
            random                   = random * 1664525u + 1013904223u;
            MeshInstanceBatch& batch = *listBatch[( random >> 8 ) % kBatchCount];
            if ( batch.isRegistered() )
            {
                registry.removeInstanceBatch( &batch );
                continue;
            }
            const uint32 slotCountBefore = PrimitiveRegistryTestAccess::getSlotCount( registry );
            registry.addInstanceBatch( &batch );
            reuseCount += PrimitiveRegistryTestAccess::getSlotCount( registry ) == slotCountBefore ? 1u : 0u;
        }

        registry.consumeDirty( listStateSlot, listTransformSlot );
        const vector<SlotContent> listFull = readAllSlots( registry );
        if ( registry.getLayoutGeneration() != trackedLayout )
        {
            listTracked   = listFull;
            trackedLayout = registry.getLayoutGeneration();
            continue;
        }
        // 부분 길: 칸은 끝에만 붙는다 — 붙은 칸은 더티로 온다. 더티 칸만 다시 읽는다.
        listTracked.resize( listFull.size() );
        for ( const uint32 slot : listStateSlot )
        {
            SW_REQUIRE_TRUE( slot < listFull.size() );
            listTracked[slot] = listFull[slot];
        }
        bAllMatched = bAllMatched && listTracked == listFull;
    }
    SW_EXPECT_TRUE( bAllMatched );
    SW_EXPECT_TRUE( reuseCount > 0u ); // 지운 배치의 자리를 다시 쓴 프레임이 있었다
}

/**
 * @brief [PrimitiveRegistryTest] 게임 시간이 멈춘 도착 단계(경과 0)는 등장 램프를 끝내지 않고, `finishTimedAssetWaits` 는 어느 길이의 램프든 한 번에 끝내 대기자를 뺀다
 * @details 렌더 정착이 게임 시간을 멈춘 동안 4 초 디더 등장이 대기자로 남아 "에셋 일 0" 이 오지 않았다(dither_appear 가 벽시계 시한에 졌다).
 */
SW_TEST_CASE( PrimitiveRegistryTest, FinishTimedAssetWaitsEndsRampThatZeroDeltaKeeps )
{
    PrimitiveRegistry registry;
    MeshComponent::FadeRamp ditherAppear;
    MeshComponent::FadeRamp slowFade;
    ditherAppear.start( Duration::fromSeconds( 4.0 ) );
    slowFade.start( Duration::fromSeconds( 600.0 ) );
    registry.addAssetWaiter( reinterpret_cast<Component*>( &ditherAppear ), &stepRamp );
    registry.addAssetWaiter( reinterpret_cast<Component*>( &slowFade ), &stepRamp );

    registry.updateAssetWaiters( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( size_t( 2 ), registry.countAssetWaiters() );

    registry.finishTimedAssetWaits();
    SW_EXPECT_EQUAL( size_t( 0 ), registry.countAssetWaiters() );
    SW_EXPECT_EQUAL( 1.0f, ditherAppear.getAlpha() );
    SW_EXPECT_EQUAL( 1.0f, slowFade.getAlpha() );
}

/**
 * @brief [PrimitiveRegistryTest] 대기 함수가 도는 중에 자기를 빼도 다른 대기자는 불리고 남는다
 * @details 예전에는 빼기가 자리를 당겨(끝 대기자를 그 자리로) 도는 쪽이 그 자리를 "다 받음" 으로 한 번 더 빼, 끝 대기자를 부르지도 않고 잃었다 — 메시가 영영 붙지 않는다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, WaiterRemovedDuringWalkDoesNotDropAnother )
{
    PrimitiveRegistry registry;
    WaiterTestItem       first{ &registry };
    WaiterTestItem       middle{ &registry };
    WaiterTestItem       last{ &registry };
    registry.addAssetWaiter( asComponent( first ), &removeSelfAndFinish );
    registry.addAssetWaiter( asComponent( middle ), &countAndKeepWaiting );
    registry.addAssetWaiter( asComponent( last ), &countAndKeepWaiting );

    registry.updateAssetWaiters( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1u, first._callCount );
    SW_EXPECT_EQUAL( 1u, middle._callCount );
    SW_EXPECT_EQUAL( 1u, last._callCount ); // 끝 대기자도 이 프레임에 불렸다
    SW_EXPECT_EQUAL( size_t( 2 ), registry.countAssetWaiters() );

    registry.removeAssetWaiter( asComponent( middle ) );
    registry.removeAssetWaiter( asComponent( last ) );
    SW_EXPECT_EQUAL( size_t( 0 ), registry.countAssetWaiters() );
}

/**
 * @brief [PrimitiveRegistryTest] 새 레지스트리의 세대는 앞 레지스트리의 어느 세대와도 같지 않다
 * @details 세대가 레지스트리마다 1 에서 시작하던 때, 장면을 바꿔 새로 만든 레지스트리의 칸 배치 세대가 지난 장면 것과 같아 GPUScene 빌더가 부분 수집을 했고
 *          지난 장면의 메시가 다음 장면에 그려졌다(severing → distortion 체인). 지난 세대를 기억한 쪽은 새 레지스트리의 변경 기록도 거슬러 가지 못한다.
 */
SW_TEST_CASE( PrimitiveRegistryTest, NewRegistryNeverRepeatsAnOldGeneration )
{
    uint64 oldSet    = 0;
    uint64 oldLayout = 0;
    uint64 oldChange = 0;
    {
        PrimitiveRegistry oldRegistry;
        oldSet    = oldRegistry.getSetGeneration();
        oldLayout = oldRegistry.getLayoutGeneration();
        oldChange = oldRegistry.getMeshChangeGeneration();
    }
    PrimitiveRegistry newRegistry;
    SW_EXPECT_TRUE( newRegistry.getLayoutGeneration() != oldLayout );
    SW_EXPECT_TRUE( newRegistry.getLayoutGeneration() != oldSet );
    SW_EXPECT_TRUE( newRegistry.getSetGeneration() != oldSet );
    SW_EXPECT_TRUE( newRegistry.getSetGeneration() != oldLayout );
    vector<uint32> listSlot;
    SW_EXPECT_FALSE( newRegistry.collectMeshChanges( oldChange, listSlot ) ); // 지난 레지스트리의 세대에서는 다시 만든다
    // 두 레지스트리를 번갈아 쓸 때(에디터 월드 ↔ PIE) 뒤 레지스트리의 세대를 기억한 채 앞 레지스트리로 돌아와도 다시 만든다.
    PrimitiveRegistry laterRegistry;
    SW_EXPECT_FALSE( newRegistry.collectMeshChanges( laterRegistry.getMeshChangeGeneration(), listSlot ) );
    SW_EXPECT_TRUE( newRegistry.collectMeshChanges( newRegistry.getMeshChangeGeneration(), listSlot ) );
    SW_EXPECT_TRUE( listSlot.empty() );
}

SW_TEST_FILE_END()
