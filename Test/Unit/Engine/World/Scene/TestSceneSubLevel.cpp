// SceneSubLevelTest — 런타임 하위 레벨(설계 "런타임 하위 레벨 · Packed Level · 원점 이동"): 앵커 아래에 펼쳐 짓고, 같은 씬을 두 번 더해도 id 가 겹치지 않으며,
// 셀에 들지 않고, 세이브 몫이 비운 매니저 위에서 그 상태로 다시 서고, 빼면 모두 내린다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Object/GameObject/GameObjectTestCount.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

namespace sw
{
    /** @brief 따라잡기로 받은 시간을 상태 칸에 모으는 테스트 컴포넌트입니다. */
    REFLECT( HideInMenu )
    class CatchUpTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        PROPERTY( Interface = ITimeCatchUp )
        TimeCatchUpPort<CatchUpTestComponent> _catchUpPort{ *this };
        PROPERTY( RuntimeState )
        float32 _away{ 0.0f };

        explicit CatchUpTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void catchUpTime( GameSeconds away ) { _away += away.count(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestSceneSubLevel )

using namespace sw;

namespace
{
    /** @struct SceneSubLevelSubsystemTestAccess @brief `SceneSubLevelSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneSubLevelSubsystemTestAccess
    {
        static constexpr const utf8* kComputeAnchorFileID = "computeAnchorFileID";
        static constexpr const utf8* kMakeMemberNodes = "makeMemberNodes";

        static uint64 computeAnchorFileID( string_view name ) { return test::ReflectedMethod<uint64( string_view )>::callStatic<SceneSubLevelSubsystem>( kComputeAnchorFileID, name ); }
        static void   makeMemberNodes( const SceneDocument& doc, string_view name, uint64 anchorFileID, vector<SceneDocument::GameObjectNode>& outListNode ) { test::ReflectedMethod<void( const SceneDocument&, string_view, uint64, vector<SceneDocument::GameObjectNode>& )>::callStatic<SceneSubLevelSubsystem>( kMakeMemberNodes, doc, name, anchorFileID, outListNode ); }
    };

    struct SceneSubLevelTestUtil
    {
        static string makeGameObject( const utf8* pID, const utf8* pName, const utf8* pPosition, const utf8* pAttach = "" )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<node id=\"%#\" name=\"%#\"><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" _localPosition=\"%#\" %# /></_listComponent></GameObject></node>",
                                  pID, pName, pName, pPosition, pAttach );
            return builder.toString();
        }

        /** @brief 하위 레벨로 넣을 씬 — Box(파일 id 1)와 Box 에 붙은 Lid(2). 바깥 씬의 씬 오브젝트 1 과 id 가 같다. */
        static string makeShopScene()
        {
            return test::SceneXMLTestUtil::makeGameObjectsXML( "Shop", { makeGameObject( "1", "Box", "0,1,0" ), makeGameObject( "2", "Lid", "0,2,0", "_attachOwner=\"Box\" _attachOwnerID=\"1\" _attachComponent=\"#0000000000000001\"" ) } );
        }

        /** @brief 바깥 씬 — 씬 오브젝트 1 하나(Ground). */
        static SceneDocument makeHostDocument()
        {
            SceneDocument doc{};
            doc._name   = "Hub";
            doc._bValid = true;
            doc._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Ground", "0,0,0" ) );
            return doc;
        }

        static string writeShop( const test::ScopedScratchDomain& domain )
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shop.scene.xml" ), makeShopScene() ).has_value() );
            return test::ScopedScratchDomain::makeID( "shop.scene.xml" ).str();
        }

        /** @brief 셀 (0,0) 의 "Near" 와 셀 (3,0) 의 "Far" 를 가진 쿠킹본 꼴의 문서. */
        static SceneDocument makeCellDocument( const utf8* pName )
        {
            SceneDocument doc{};
            doc._name                                   = pName;
            doc._sceneSettings._bStreaming              = true;
            doc._sceneSettings._cellGrid._cellSize      = 10.0f;
            doc._sceneSettings._cellGrid._loadingRadius = 6.0f;
            doc._sceneSettings._maxCellLoadsPerFrame    = 4;
            doc._sceneSettings._addToWorldBudgetMicroseconds = 1000'000'000u; // 예산에 걸리지 않게 크게 둔다
            doc._bValid                                 = true;
            for ( int32 index = 0; index < 2; ++index )
            {
                SceneDocument::StreamingCell cell{};
                cell._cell = StreamingCellCoord{ index * 3, 0 };
                cell._listGameObjectNode.push_back( test::SceneTestNode::make( static_cast<uint64>( index ) + 1, index == 0 ? "Near" : "Far", index == 0 ? "2,0,5" : "32,0,5" ) );
                doc._listStreamingCell.push_back( std::move( cell ) );
            }
            return doc;
        }

        /** @brief 셀 문서를 쿠킹본으로 써 (100,0,0)의 하위 레벨 "Annex" 로 더한다. */
        static void addCellSubLevel( const test::ScopedScratchDomain& domain, Scene& scene )
        {
            SW_EXPECT_TRUE( makeCellDocument( "Cells" ).save( domain.makeDiskPath( "cells.scene.bin" ), SerializeFormat::Binary ) );
            SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
            SW_EXPECT_TRUE( subLevels.addSubLevel( scene, "Annex", test::ScopedScratchDomain::makeID( "cells.scene.bin" ).str(),
                                                   SceneSubLevelSubsystem::Placement{ float3{ 100.0f, 0.0f, 0.0f }, float3{} } ) );
        }

        /** @brief 원점 @p viewer 하나로 몇 프레임 올리고 내린다. */
        static void stream( Scene& scene, const float3& viewer )
        {
            GameObjectManager&       objects   = *scene.getObjectManager();
            SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
            const StreamingSource    source{ viewer, 6.0f, Priority::Normal };
            SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
            for ( uint32 frame = 0; frame < 8; ++frame )
            {
                objects.getSubsystem<SceneSubLevelSubsystem>().update( GameSeconds{ 0.0f } );
                streaming.update( GameSeconds{ 0.0f } );
                objects.mergePendingAdds();
            }
        }

        static uint32 countNamed( GameObjectManager& objects, const utf8* pName ) { return test::GameObjectTestCount::countLiveNamed( objects, pName ); }

        static float3 worldPosition( GameObjectManager& objects, const utf8* pName )
        {
            const GameObject*     pObject = objects.findGameObjectByName( hashed_string( pName ) );
            const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            SW_EXPECT_TRUE( pScene != nullptr );
            return pScene != nullptr ? pScene->getWorldPosition() : float3{};
        }
    };
    using Util = SceneSubLevelTestUtil;

} // namespace

/** @brief [SceneSubLevelTest] 여러 프레임에 나눠 짓는 중에도 앵커는 하위 레벨의 것이다 — 그때 찍은 세이브가 앵커를 씬 섹션에 실으면 복원한 하위 레벨이 앵커를 세우지 못한다 */
SW_TEST_CASE( SceneSubLevelTest, AnchorBelongsToTheSubLevelWhileBuilding )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ false };
    const string                    shopPath          = Util::writeShop( domain );
    SceneDocument                   host              = Util::makeHostDocument();
    host._sceneSettings._addToWorldBudgetMicroseconds = 1; // 씬 오브젝트 하나마다 예산을 넘긴다
    Scene scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{} ) );
    SubLevelState state{ SubLevelState::Loading };
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        subLevels.update( GameSeconds{ 0.0f } ); // 문서 읽기가 끝난 갱신이 첫 씬 오브젝트까지 짓는다
        return subLevels.tryGetSubLevelState( "Shop", state ) && state != SubLevelState::Loading;
    } ) );
    SW_REQUIRE_TRUE( state == SubLevelState::Building );

    objects.mergePendingAdds();
    const GameObject* pAnchor = objects.findGameObjectByName( hashed_string( "Shop" ) );
    SW_REQUIRE_TRUE( pAnchor != nullptr );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pAnchor, Scene::PartType::SubLevel ) != nullptr );
}

/** @brief [SceneSubLevelTest] 더한 씬은 다음 갱신에 앵커 아래로 펼쳐 서고(자리 · 부착 · 늘 올라 있음), 빼면 앵커와 멤버가 모두 내려간다 */
SW_TEST_CASE( SceneSubLevelTest, AddBuildsUnderAnchorAndRemoveUnloads )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();

    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 100.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    SubLevelState state{ SubLevelState::Queued };
    SW_REQUIRE_TRUE( subLevels.tryGetSubLevelState( "Shop", state ) );
    SW_EXPECT_TRUE( state == SubLevelState::Loading );              // 문서는 워커가 읽는다 — 게임 스레드는 기다리지 않는다
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Shop/Box" ) ); // 받기만 한다 — 짓는 것은 갱신이다
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );

    GameObject* pAnchor = objects.findGameObjectByName( hashed_string( "Shop" ) );
    GameObject* pBox    = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    GameObject* pLid    = objects.findGameObjectByName( hashed_string( "Shop/Lid" ) );
    SW_REQUIRE_TRUE( pAnchor != nullptr && pBox != nullptr && pLid != nullptr );
    SW_EXPECT_TRUE( pBox->getParent() == pAnchor );
    SW_EXPECT_TRUE( pLid->getParent() == pBox ); // 내부 id 1 이 바깥 씬의 Ground(1)로 가지 않는다
    SW_EXPECT_TRUE( pAnchor->isAlwaysLoaded() ); // 스트리밍 셀이 삼키지 않는다
    SW_EXPECT_EQUAL( 100.0f, Util::worldPosition( objects, "Shop/Box" )._x );
    SW_EXPECT_EQUAL( 1.0f, Util::worldPosition( objects, "Shop/Box" )._y );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pLid, Scene::PartType::SubLevel ) != nullptr );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( objects.findGameObjectByName( hashed_string( "Ground" ) ) ) == nullptr );
    SW_EXPECT_TRUE( subLevels.isObjectInSubLevel( "Shop", pLid->getObjectID() ) );
    SW_EXPECT_FALSE( subLevels.isObjectInSubLevel( "other", pLid->getObjectID() ) );
    SW_EXPECT_FALSE( subLevels.isObjectInSubLevel( "Shop", objects.findGameObjectByName( hashed_string( "Ground" ) )->getObjectID() ) );
    // 앵커의 넓은 id 는 다음 파일 id 를 끌어올리지 않는다.
    SW_EXPECT_EQUAL( SceneSubLevelSubsystemTestAccess::computeAnchorFileID( "Shop" ), scene.findFileID( pAnchor->getObjectID() ) );
    GameObject* pSpawned = objects.createGameObject( hashed_string( "Spawned" ) );
    SW_REQUIRE_NOT_NULL( pSpawned );
    SW_EXPECT_EQUAL( uint64{ 2 }, scene.getOrAssignFileID( pSpawned->getObjectID() ) );

    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Shop" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Shop" ) );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Shop/Box" ) );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Shop/Lid" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Ground" ) );
}

/** @brief [SceneSubLevelTest] 플레이 종료 복원은 하위 레벨이 오르내린 때만 내용 번호를 올린다 — 없는 씬에서 오르면 내비메시가 되돌린 씬을 플레이 때의 경계와 견줘 경고한다 */
SW_TEST_CASE( SceneSubLevelTest, RestoreCountsOnlyWhenSubLevelsChange )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    const string                             shopPath = Util::writeShop( domain );
    Scene                                    scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();

    const uint64 emptySerial = subLevels.getContentSerial();
    scene.restoreAssembly( scene.captureAssembly() );
    SW_EXPECT_EQUAL( emptySerial, subLevels.getContentSerial() );

    Scene::AssemblySnapshot beforeAdd = scene.captureAssembly();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{} ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    const uint64 loadedSerial = subLevels.getContentSerial();
    scene.restoreAssembly( std::move( beforeAdd ) ); // 플레이가 더한 하위 레벨이 사라진다
    SW_EXPECT_TRUE( loadedSerial < subLevels.getContentSerial() );
}

/** @brief [SceneSubLevelTest] 하위 레벨 셀의 오르내림은 호스트의 번호를 올리고, 경계는 놓은 자리((100,0,0))를 더한 호스트 좌표다 — 내비메시 타일이 그것으로 다시 잰다 */
SW_TEST_CASE( SceneSubLevelTest, CellChangesCountOnTheHostWithPlacedBounds )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Scene                                    scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::addCellSubLevel( domain, scene );
    const uint64 serial = streaming.getChangeSerial();
    Util::stream( scene, float3{ 102.0f, 0.0f, 5.0f } ); // Near 셀 위
    SW_REQUIRE_EQUAL( 1u, Util::countNamed( objects, "Annex/Near" ) );
    SW_EXPECT_TRUE( streaming.getChangeSerial() > serial );
    vector<StreamingCellBounds> listBound;
    streaming.collectBoundsChangedSince( serial, listBound );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listBound.size() );
    SW_EXPECT_TRUE( listBound[0].contains( float3{ 102.0f, 0.0f, 5.0f } ) );
}

/** @brief [SceneSubLevelTest] 같은 씬을 다른 이름으로 두 번 더하면 파일 id 가 겹치지 않고 각자 자기 앵커 안에서 잇는다 — 같은 이름은 받지 않고 없는 씬은 읽은 뒤 실패한다 */
SW_TEST_CASE( SceneSubLevelTest, SameSceneTwiceDoesNotShareIds )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();

    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "East", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 10.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "West", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ -10.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    SW_EXPECT_LOG( "SceneSubLevels.NameTaken" );
    SW_EXPECT_LOG( "Scene.FileNotFound" );
    SW_EXPECT_LOG( "SceneSubLevels.SceneNotLoaded" );
    SW_EXPECT_FALSE( subLevels.addSubLevel( scene, "East", shopPath, SceneSubLevelSubsystem::Placement{} ) );
    SW_EXPECT_TRUE( subLevels.addSubLevel( scene, "Nowhere", "missing/nothing.scene.xml", SceneSubLevelSubsystem::Placement{} ) ); // 읽기는 비동기다 — 없는 씬은 읽은 뒤 안다
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( 2u, subLevels.getLoadedSubLevelCount() );
    SubLevelState nowhere{ SubLevelState::Queued };
    SW_REQUIRE_TRUE( subLevels.tryGetSubLevelState( "Nowhere", nowhere ) );
    SW_EXPECT_TRUE( nowhere == SubLevelState::Failed );

    const GameObject* pEastLid = objects.findGameObjectByName( hashed_string( "East/Lid" ) );
    const GameObject* pWestLid = objects.findGameObjectByName( hashed_string( "West/Lid" ) );
    const GameObject* pEastBox = objects.findGameObjectByName( hashed_string( "East/Box" ) );
    SW_REQUIRE_TRUE( pEastLid != nullptr && pWestLid != nullptr && pEastBox != nullptr );
    SW_EXPECT_TRUE( pEastLid->getParent() == pEastBox );
    SW_EXPECT_NOT_EQUAL( scene.findFileID( pEastLid->getObjectID() ), scene.findFileID( pWestLid->getObjectID() ) );
    SW_EXPECT_EQUAL( -10.0f, Util::worldPosition( objects, "West/Lid" )._x );
}

/** @brief [SceneSubLevelTest] 문서의 멤버 옮기기는 파일 안 씬 인스턴스 펼치기와 같은 규칙이다 — 파일 id · 글 범위 · 쿠킹 상태 범위가 앵커 범위로 옮고, 앵커 없는 멤버는 이 앵커에 붙는다 */
SW_TEST_CASE( SceneSubLevelTest, MemberNodesUseTheAnchorScope )
{
    SceneDocument                  doc{};
    SceneDocument::GameObjectNode node{};
    node._fileID = 3;
    node._name   = "Crate";
    doc._listGameObjectNode.push_back( node );
    node._fileID               = 4;
    node._instanceAnchorFileID = 3; // 안쪽 인스턴스의 멤버
    doc._listGameObjectNode.push_back( node );

    const uint64                          anchorFileID = SceneSubLevelSubsystemTestAccess::computeAnchorFileID( "Yard" );
    const uint64                          scope        = SceneDocument::computeInstanceIDScope( anchorFileID );
    vector<SceneDocument::GameObjectNode> listNode;
    SceneSubLevelSubsystemTestAccess::makeMemberNodes( doc, "Yard", anchorFileID, listNode );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listNode.size() );
    SW_EXPECT_EQUAL( uint64{ 3 } ^ scope, listNode[0]._fileID );
    SW_EXPECT_EQUAL( anchorFileID, listNode[0]._instanceAnchorFileID );
    SW_EXPECT_EQUAL( scope, listNode[0]._idScope );
    SW_EXPECT_EQUAL( scope, listNode[0]._cookedStateIDScope );
    SW_EXPECT_EQUAL( uint64{ 3 } ^ scope, listNode[1]._instanceAnchorFileID );
    SW_EXPECT_EQUAL( string( "Yard/Crate" ), listNode[0]._name );
    SW_EXPECT_EQUAL( anchorFileID, SceneSubLevelSubsystemTestAccess::computeAnchorFileID( "Yard" ) ); // 프로세스가 달라도 같은 이름이면 같다
    SW_EXPECT_NOT_EQUAL( anchorFileID, SceneSubLevelSubsystemTestAccess::computeAnchorFileID( "yard" ) );
}

/**
 * @brief [SceneSubLevelTest] 세이브 몫은 다 지은 하위 레벨의 지금 상태(앵커 포함)를 싣고, 비운 매니저(복원) 위에서 그 상태로 다시 선다 — 저장 뒤에 바꾼 것은 덮이고 문서를 다시 읽지 않는다
 */
SW_TEST_CASE( SceneSubLevelTest, SaveStateRestoresOverAClearedManager )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 100.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();

    GameObject* pBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    SW_REQUIRE_TRUE( pBox != nullptr && pBox->getPrimarySceneComponent() != nullptr );
    pBox->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 1.0f, 0.0f } );

    vector<uint8> bytes;
    SceneSubLevelSubsystem::SaveState written;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneSubLevelSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listSubLevel.size() );
    SW_EXPECT_EQUAL( string( "Shop" ), state._listSubLevel[0]._name );
    pBox->getPrimarySceneComponent()->setLocalPosition( float3{ 9.0f, 1.0f, 0.0f } ); // 저장 뒤에 바꾼다 — 복원이 덮는다

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );                                                     // 비우면 버린다 — 세이브가 다시 세운다
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shop.scene.xml" ), "broken" ).has_value() ); // 복원은 문서를 다시 읽지 않는다
    subLevels.applySaveState( scene, std::move( state ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop/Box" ) );
    SW_EXPECT_EQUAL( 105.0f, Util::worldPosition( objects, "Shop/Box" )._x );
    const GameObject* pAnchor = objects.findGameObjectByName( hashed_string( "Shop" ) );
    const GameObject* pLid    = objects.findGameObjectByName( hashed_string( "Shop/Lid" ) );
    SW_REQUIRE_TRUE( pAnchor != nullptr && pLid != nullptr );
    SW_EXPECT_TRUE( pAnchor->isAlwaysLoaded() );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pLid, Scene::PartType::SubLevel ) != nullptr );
}

/**
 * @brief [SceneSubLevelTest] 문서를 읽는 중에 저장하면 씬 경로만 실리고, 복원이 문서를 다시 읽어 세운다 — 빈 하위 레벨로 서지 않는다
 * @details 거두기 전(갱신을 돌리지 않았다)이라 읽기가 실제로 끝났어도 단계는 `Loading` 이다 — 워커 속도와 무관하다.
 */
SW_TEST_CASE( SceneSubLevelTest, SaveWhileReadingReadsAgainOnRestore )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 100.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    vector<uint8> bytes;
    SceneSubLevelSubsystem::SaveState written;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneSubLevelSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listSubLevel.size() );
    SW_EXPECT_FALSE( state._listSubLevel[0]._bRead );
    SW_EXPECT_TRUE( state._listSubLevel[0]._listNode.empty() );

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    subLevels.applySaveState( scene, std::move( state ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop/Box" ) );
    SW_EXPECT_EQUAL( 100.0f, Util::worldPosition( objects, "Shop/Box" )._x );
}

/**
 * @brief [SceneSubLevelTest] 복원 자리에서 짓기(`instantiateRestoredSubLevels`)는 읽는 중에 찍힌 하위 레벨도 그 읽기를 기다려 갱신 없이 세운다 — 앵커를 파일 id 로 찾는다
 * @details 결정적 실행 정책을 걸지 않는다. 기다림은 정책이 아니라 복원 자리가 정한다.
 */
SW_TEST_CASE( SceneSubLevelTest, RestoredSubLevelBuildsWithoutUpdate )
{
    const test::ScopedScratchDomain domain;
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 100.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    vector<uint8> bytes;
    SceneSubLevelSubsystem::SaveState written;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneSubLevelSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listSubLevel.size() );
    SW_EXPECT_FALSE( state._listSubLevel[0]._bRead );

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    subLevels.applySaveState( scene, std::move( state ) );
    subLevels.instantiateRestoredSubLevels();
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    SW_EXPECT_TRUE( scene.findObjectIDByFileID( SceneSubLevelSubsystemTestAccess::computeAnchorFileID( "Shop" ) ) != 0 );
    objects.mergePendingAdds();
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop/Box" ) );
}

/** @brief [SceneSubLevelTest] 읽는 중에 빼면 결과를 버리고 남은 것이 없다 */
SW_TEST_CASE( SceneSubLevelTest, RemoveWhileReadingLeavesNothing )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ false };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{} ) );
    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Shop" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Shop" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Ground" ) );
}

/** @brief [SceneSubLevelTest] 짓기 허락을 기다리는 하위 레벨은 다 읽어도(`Queued`) 짓지 않고, 허락한 갱신에 짓는다 — 넷 세션이 모두의 준비를 기다리는 자리다 */
SW_TEST_CASE( SceneSubLevelTest, HeldSubLevelBuildsOnlyAfterRelease )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&                objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem&           subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SceneSubLevelSubsystem::Placement placement;
    placement._position = float3{ 3.0f, 0.0f, 0.0f };
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, placement, SubLevelBuildStart::OnRelease ) );
    SW_EXPECT_TRUE( subLevels.isBuildHeld( "Shop" ) );
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        subLevels.update( GameSeconds{ 0.0f } );
    }
    SubLevelState state{ SubLevelState::Loading };
    SW_REQUIRE_TRUE( subLevels.tryGetSubLevelState( "Shop", state ) );
    SW_EXPECT_TRUE( state == SubLevelState::Queued );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Shop" ) ) == nullptr );
    SW_REQUIRE_TRUE( subLevels.findPlacement( "Shop" ).has_value() );
    SW_EXPECT_TRUE( subLevels.findPlacement( "Shop" )->_position == placement._position );
    SW_EXPECT_FALSE( subLevels.findPlacement( "Other" ).has_value() );

    subLevels.releaseBuild( "Shop" );
    SW_EXPECT_FALSE( subLevels.isBuildHeld( "Shop" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( subLevels.tryGetSubLevelState( "Shop", state ) );
    SW_EXPECT_TRUE( state == SubLevelState::Loaded );
}

/** @brief [SceneSubLevelTest] 빼고 바로 같은 이름으로 더하면 받는다 — 다음 갱신이 옛것을 내린 뒤 새 자리에 다시 세운다(앵커 id 가 겹치지 않는다) */
SW_TEST_CASE( SceneSubLevelTest, RemoveThenAddSameNameRebuilds )
{
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 100.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    const GameObject* pOldBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    SW_REQUIRE_TRUE( pOldBox != nullptr );
    const uint64 oldBoxID = pOldBox->getObjectID();

    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Shop" ) );
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ 200.0f, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    SubLevelState state{ SubLevelState::Queued };
    SW_REQUIRE_TRUE( subLevels.tryGetSubLevelState( "Shop", state ) );
    SW_EXPECT_TRUE( state == SubLevelState::Loading ); // 이름으로 찾으면 새것이다
    SW_EXPECT_EQUAL( 2u, subLevels.getSubLevelCount() );

    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    SW_EXPECT_EQUAL( 1u, subLevels.getSubLevelCount() );
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Shop/Box" ) );
    SW_EXPECT_EQUAL( 200.0f, Util::worldPosition( objects, "Shop/Box" )._x );
    const GameObject* pNewBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    const GameObject* pAnchor = objects.findGameObjectByName( hashed_string( "Shop" ) );
    SW_REQUIRE_TRUE( pNewBox != nullptr && pAnchor != nullptr );
    SW_EXPECT_NOT_EQUAL( oldBoxID, pNewBox->getObjectID() );
    SW_EXPECT_EQUAL( SceneSubLevelSubsystemTestAccess::computeAnchorFileID( "Shop" ), scene.findFileID( pAnchor->getObjectID() ) );
    SW_EXPECT_TRUE( subLevels.isObjectInSubLevel( "Shop", pNewBox->getObjectID() ) );
}

/** @brief [SceneSubLevelTest] 자리 · 회전이 유한하지 않은 하위 레벨은 더하기와 세이브 읽기에서 모두 거절된다 — 앵커가 NaN 자리에 서지 않는다 */
SW_TEST_CASE( SceneSubLevelTest, NonFinitePlacementIsRefused )
{
    SW_EXPECT_LOG( "SceneSubLevels.PlacementInvalid" );
    SW_EXPECT_LOG( "SceneSubLevels.SaveCorrupted" );
    const test::ScopedScratchDomain domain;
    const test::ScopedDeterministicRunPolicy    finishJobs{ true };
    const string                    shopPath = Util::writeShop( domain );
    Scene                           scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
    const float32           nan       = std::numeric_limits<float32>::quiet_NaN();
    const float32           infinity  = std::numeric_limits<float32>::infinity();
    SW_EXPECT_FALSE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{ nan, 0.0f, 0.0f },
                                                                         float3{}
    } ) );
    SW_EXPECT_FALSE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{
                                                                         float3{},
                                                                         float3{ 0.0f, infinity, 0.0f }
    } ) );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );

    // 같은 하위 레벨을 자리만 바꿔 세이브에 싣는다. 유한한 자리는 읽히고 NaN 자리는 깨진 세이브다.
    const auto readWithPlacement = [&scene, &subLevels, &shopPath]( const SceneSubLevelSubsystem::Placement& placement ) -> bool
    {
        SceneSubLevelSubsystem::State captured{};
        captured._listSubLevel.push_back( SubLevelSnapshot::Entry{ "Shop", shopPath, placement, 0, {} } );
        subLevels.restoreState( scene, std::move( captured ) );
        vector<uint8> bytes;
        SceneSubLevelSubsystem::SaveState written;
        SW_EXPECT_TRUE( subLevels.captureSaveState( written ) );
        SW_EXPECT_TRUE( StateIO::writeBytes( written, bytes ) );
        SceneSubLevelSubsystem::SaveState state;
        return SceneSubLevelSubsystem::readSaveState( bytes.data(), bytes.size(), state );
    };
    SW_EXPECT_TRUE( readWithPlacement( SceneSubLevelSubsystem::Placement{
        float3{ 1.0f, 0.0f, 0.0f },
        float3{}
    } ) );
    SW_EXPECT_FALSE( readWithPlacement( SceneSubLevelSubsystem::Placement{
        float3{ 0.0f, nan, 0.0f },
        float3{}
    } ) );
}

/** @brief [SceneSubLevelTest] 세이브의 하위 레벨 하나가 콘텐츠에 없는 씬을 가리키면 그것만 빠지고 나머지는 읽힌다 — 패치로 씬 하나를 지워도 세이브 전체를 버리지 않는다 */
SW_TEST_CASE( SceneSubLevelTest, MissingSceneDropsOnlyThatSubLevel )
{
    SW_EXPECT_LOG( "SceneSubLevels.SaveSceneMissing" );
    const test::ScopedScratchDomain domain;
    const string                    shopPath = Util::writeShop( domain );
    // 지운 씬은 색인에 없는 GUID 참조로 놓인다(색인에 없는 경로 글은 쓸 때 그대로 적힌다).
    SceneSubLevelSubsystem::SaveState saved;
    saved._listSubLevel.push_back( SceneSubLevelSubsystem::SavedSubLevel{
        { string( "Gone" ), string( "guid:0000000000000000000000000000dead" ) }
    } );
    saved._listSubLevel.push_back( SceneSubLevelSubsystem::SavedSubLevel{
        { string( "Shop" ), shopPath }
    } );
    Archive arch;
    saved.writeState( arch );
    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneSubLevelSubsystem::readSaveState( arch.getData(), arch.getSize(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listSubLevel.size() );
    SW_EXPECT_EQUAL( string( "Shop" ), state._listSubLevel[0]._name );
    SW_EXPECT_EQUAL( shopPath, state._listSubLevel[0]._scenePath );
}

/** @brief [SceneSubLevelTest] 상태를 들고 내린 하위 레벨은 세이브를 거쳐도 그 상태로 다시 서고, 내려가 있던 세계 시간에 배속을 곱해 따라잡는다. 빼기는 버린다 */
SW_TEST_CASE( SceneSubLevelTest, HoldKeepsStateAndCatchesUpScaledTime )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    const string                             shopPath = Util::writeShop( domain );
    Scene                                    scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const auto              stand     = [&]()
    {
        SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{} ) );
        subLevels.update( GameSeconds{ 0.0f } );
        objects.mergePendingAdds();
    };
    stand();
    GameObject* pBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    SW_REQUIRE_TRUE( pBox != nullptr );
    SW_REQUIRE_NOT_NULL( pBox->addComponent<CatchUpTestComponent>() );
    pBox->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 1.0f, 0.0f } );

    SW_REQUIRE_TRUE( subLevels.stashSubLevel( "Shop", 0.5f ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Shop/Box" ) );
    objects.getTimeClocks().beginFrame( GameSeconds{ 8.0f } );

    vector<uint8>                     bytes;
    SceneSubLevelSubsystem::SaveState written;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneSubLevelSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listSubLevel.size() );
    SW_EXPECT_TRUE( state._listSubLevel[0]._bHeld );
    subLevels.applySaveState( scene, std::move( state ) );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );

    stand();
    pBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    SW_REQUIRE_TRUE( pBox != nullptr );
    SW_EXPECT_EQUAL( 5.0f, Util::worldPosition( objects, "Shop/Box" )._x );
    const CatchUpTestComponent* pCatchUp = pBox->getComponent<CatchUpTestComponent>();
    SW_REQUIRE_NOT_NULL( pCatchUp );
    SW_EXPECT_NEAR( 4.0f, pCatchUp->_away, 0.001f );

    // 내리기 요청 뒤 갱신 전에 다시 더해도 상태를 잃지 않고, 떠 둔 것이 따로 남지 않는다
    pBox->getPrimarySceneComponent()->setLocalPosition( float3{ 7.0f, 1.0f, 0.0f } );
    SW_REQUIRE_TRUE( subLevels.stashSubLevel( "Shop", 1.0f ) );
    stand();
    SW_EXPECT_EQUAL( 7.0f, Util::worldPosition( objects, "Shop/Box" )._x );
    SW_REQUIRE_TRUE( subLevels.captureSaveState( written ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, written._listSubLevel.size() );

    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Shop" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    stand();
    SW_EXPECT_EQUAL( 0.0f, Util::worldPosition( objects, "Shop/Box" )._x );
}

/**
 * @brief [SceneSubLevelTest] 세이브에 싣지 않기로 떠 둔 상태는 세이브 목적으로 뜨면 빠지고 같은 실행의 스냅숏에는 실린다. 떠 둔 상태를 버리면 다음에는 문서로 선다
 * @details 내리기 앞(떠 두기 요청)과 뒤(내려간 상태)를 다 본다 — 둘은 다른 목록이다.
 */
SW_TEST_CASE( SceneSubLevelTest, HeldStateCanStayOutOfTheSaveAndBeDiscarded )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    const string                             shopPath = Util::writeShop( domain );
    Scene                                    scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const auto              stand     = [&]()
    {
        SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", shopPath, SceneSubLevelSubsystem::Placement{} ) );
        subLevels.update( GameSeconds{ 0.0f } );
        objects.mergePendingAdds();
    };
    stand();
    GameObject* const pBox = objects.findGameObjectByName( hashed_string( "Shop/Box" ) );
    SW_REQUIRE_NOT_NULL( pBox );
    pBox->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 1.0f, 0.0f } );
    SW_REQUIRE_TRUE( subLevels.stashSubLevel( "Shop", 1.0f, false ) );

    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( state, SerializePurpose::SaveGame ) );
    SW_EXPECT_TRUE( state._listSubLevel.empty() );
    SW_REQUIRE_TRUE( subLevels.captureSaveState( state ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, state._listSubLevel.size() );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( subLevels.captureSaveState( state, SerializePurpose::SaveGame ) );
    SW_EXPECT_TRUE( state._listSubLevel.empty() );
    SW_REQUIRE_TRUE( subLevels.captureSaveState( state ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, state._listSubLevel.size() );

    stand();
    SW_EXPECT_EQUAL( 5.0f, Util::worldPosition( objects, "Shop/Box" )._x );
    SW_REQUIRE_TRUE( subLevels.stashSubLevel( "Shop", 1.0f ) );
    subLevels.discardHeldState( "Shop" ); // 내리기 앞이다 — 내릴 때도 상태를 뜨지 않는다
    subLevels.update( GameSeconds{ 0.0f } );
    stand();
    SW_EXPECT_EQUAL( 0.0f, Util::worldPosition( objects, "Shop/Box" )._x );
}

/** @brief [SceneSubLevelTest] 문서가 레이어를 선언했거나 레이어에 붙은 씬 오브젝트가 있으면 데이터 레이어를 쓰는 씬이다 — 하위 레벨과 월드 표의 쿠킹 검사가 같은 판정을 쓴다 */
SW_TEST_CASE( SceneSubLevelTest, DocumentKnowsWhetherItUsesDataLayers )
{
    SceneDocument plain = Util::makeHostDocument();
    SW_EXPECT_FALSE( plain.usesDataLayers() );
    SceneDocument     declared = Util::makeHostDocument();
    SceneDataLayerDef winter;
    winter._name = "Winter";
    declared._sceneSettings._listDataLayer.push_back( winter );
    SW_EXPECT_TRUE( declared.usesDataLayers() );
    plain._listGameObjectNode[0]._listDataLayer.push_back( "Winter" );
    SW_EXPECT_TRUE( plain.usesDataLayers() );
}

/** @brief [SceneSubLevelTest] 갱신 접근 선언에 Transform 쓰기가 있다— 앵커의 자리 · 회전을 놓으므로 Transform 을 읽는 시스템과 같이 돌지 않는다 */
SW_TEST_CASE( SceneSubLevelTest, UpdateAccessDeclaresTransformWrite )
{
    const SceneFrameAccess& access = SceneSubLevelSubsystem::getSceneSubsystemRegistration()._updateAccess;
    SW_EXPECT_TRUE( access._writes.contains( SceneDataType::Structure ) );
    SW_EXPECT_TRUE( access._writes.contains( SceneDataType::Transform ) );
}

/** @brief [SceneSubLevelTest] 셀을 나눈 하위 레벨은 제 격자로 올리고(원점은 놓은 자리만큼 옮겨 잰다), 호스트의 같은 좌표 셀과 섞이지 않으며, 빼면 셀 오브젝트도 내려간다 */
SW_TEST_CASE( SceneSubLevelTest, CellSubLevelStreamsOnItsOwnGrid )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Scene                                    scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeCellDocument( "Host" ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem&  subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::addCellSubLevel( domain, scene );
    Util::stream( scene, float3{ 102.0f, 0.0f, 5.0f } );

    GameObject* const pNear = objects.findGameObjectByName( hashed_string( "Annex/Near" ) );
    SW_REQUIRE_NOT_NULL( pNear );
    SW_EXPECT_NEAR( 102.0f, Util::worldPosition( objects, "Annex/Near" )._x, 0.01f );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Annex/Far" ) );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Near" ) ); // 호스트의 같은 좌표 셀은 원점이 멀다
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pNear, Scene::PartType::Cell ) != nullptr );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pNear, Scene::PartType::SubLevel ) != nullptr ); // 셀 몫이면서 앵커를 거쳐 하위 레벨 몫이다
    SW_EXPECT_TRUE( streaming.isFloorMissing( float3{ 132.0f, 0.0f, 5.0f } ) );
    SW_EXPECT_FALSE( streaming.isFloorMissing( float3{ 102.0f, 0.0f, 5.0f } ) );

    Util::stream( scene, float3{ 132.0f, 0.0f, 5.0f } );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Annex/Far" ) );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Annex/Near" ) );

    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Annex" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( streaming.findSubLevelGrid( "Annex" ) == nullptr );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Annex/Far" ) );
}

/**
 * @brief [SceneSubLevelTest] 바닥 번호는 격자를 어느 길로 놓아도(빼기 · 비우기 · 씬 내리기) 오르기만 한다
 * @details 변이: 놓은 격자의 번호를 합치지 않으면 번호가 줄었다가 옛 값을 다시 지나, 물리가 지난 답(쥔 바디)을 그대로 믿는다.
 */
SW_TEST_CASE( SceneSubLevelTest, FloorSerialNeverFallsWhenGridsGo )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Scene                                    scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeCellDocument( "Host" ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem&  subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    const float3             viewer{ 102.0f, 0.0f, 5.0f };

    Util::addCellSubLevel( domain, scene );
    Util::stream( scene, viewer );
    uint64 serial = streaming.getFloorSerial();
    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Annex" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( streaming.findSubLevelGrid( "Annex" ) == nullptr );
    SW_EXPECT_TRUE( streaming.getFloorSerial() > serial );

    Util::addCellSubLevel( domain, scene );
    Util::stream( scene, viewer );
    SW_REQUIRE_TRUE( streaming.findSubLevelGrid( "Annex" ) != nullptr );
    serial = streaming.getFloorSerial();
    streaming.endScene(); // 하위 레벨 격자가 선 채 씬을 내린다
    SW_EXPECT_TRUE( streaming.findSubLevelGrid( "Annex" ) == nullptr );
    SW_EXPECT_FALSE( streaming.hasStreamingCells() );
    SW_EXPECT_TRUE( streaming.getFloorSerial() > serial );
}

/**
 * @brief [SceneSubLevelTest] 앵커에서 뗀 하위 레벨의 셀 오브젝트는 자리가 있는 루트여도 호스트의 셀로 옮지 않고, 호스트의 셀이 내려가도 남는다
 * @details 변이: 호스트가 다른 묶음에 든 루트를 런타임 스폰으로 보면 한 오브젝트가 두 셀에 들어, 호스트의 셀과 함께 지워지고 세이브에 두 번 실린다.
 */
SW_TEST_CASE( SceneSubLevelTest, DetachedSubLevelCellObjectStaysOutOfHostCells )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Scene                                    scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeCellDocument( "Host" ) ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    Util::addCellSubLevel( domain, scene );
    // 하위 레벨의 Near(102)와 호스트의 Far(32)를 함께 올린다
    StreamingSource arrSource[] = {
        StreamingSource{ float3{ 102.0f, 0.0f, 5.0f }, 6.0f, Priority::Normal},
        StreamingSource{  float3{ 32.0f, 0.0f, 5.0f }, 6.0f, Priority::Normal}
    };
    const auto stream = [&]()
    {
        SW_REQUIRE_TRUE( streaming.setExternalSources( span<const StreamingSource>( arrSource, 2 ) ) );
        for ( uint32 frame = 0; frame < 8; ++frame )
        {
            objects.getSubsystem<SceneSubLevelSubsystem>().update( GameSeconds{ 0.0f } );
            streaming.update( GameSeconds{ 0.0f } );
            objects.mergePendingAdds();
        }
    };
    stream();
    GameObject* const pNear = objects.findGameObjectByName( hashed_string( "Annex/Near" ) );
    SW_REQUIRE_NOT_NULL( pNear );
    SW_REQUIRE_EQUAL( 1u, Util::countNamed( objects, "Far" ) );
    pNear->detachFromParent( AttachRule::KeepWorld ); // 게임이 앵커에서 뗐다
    pNear->getPrimarySceneComponent()->setLocalPosition( float3{ 500.0f, 0.0f, 5.0f } ); // 모든 원점의 반경 밖
    const uint64             nearID = pNear->getObjectID();
    const Scene::Part* const pPart  = scene.getPartMembership().find( nearID );
    SW_REQUIRE_NOT_NULL( pPart );
    const uint64 anchorObjectID = pPart->_anchorObjectID;
    SW_EXPECT_TRUE( anchorObjectID != 0 );

    arrSource[1]._position = float3{ 2.0f, 0.0f, 5.0f }; // 호스트의 Far 셀이 내려간다 — 이때 루트의 소속을 다시 본다
    stream();
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Far" ) );
    SW_EXPECT_TRUE( objects.findGameObjectByID( nearID ) != nullptr );
    const Scene::Part* const pAfter = scene.getPartMembership().find( nearID );
    SW_REQUIRE_NOT_NULL( pAfter );
    SW_EXPECT_EQUAL( anchorObjectID, pAfter->_anchorObjectID );
}

/** @brief [SceneSubLevelTest] 셀 오브젝트의 상태는 떠 두었다 다시 더해도, 세이브 바이트를 거쳐 복원해도 남는다 */
SW_TEST_CASE( SceneSubLevelTest, CellSubLevelKeepsCellState )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Scene                                    scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeHostDocument() ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const float3            viewer{ 102.0f, 0.0f, 5.0f };
    Util::addCellSubLevel( domain, scene );
    Util::stream( scene, viewer );

    GameObject* pNear = objects.findGameObjectByName( hashed_string( "Annex/Near" ) );
    SW_REQUIRE_NOT_NULL( pNear );
    pNear->getPrimarySceneComponent()->setLocalPosition( float3{ 4.0f, 0.0f, 5.0f } );

    SW_REQUIRE_TRUE( subLevels.stashSubLevel( "Annex", 1.0f ) );
    subLevels.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, Util::countNamed( objects, "Annex/Near" ) );
    Util::addCellSubLevel( domain, scene );
    Util::stream( scene, viewer );
    SW_EXPECT_NEAR( 104.0f, Util::worldPosition( objects, "Annex/Near" )._x, 0.01f );

    vector<uint8>                     bytes;
    SceneSubLevelSubsystem::SaveState written;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneSubLevelSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneSubLevelSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    subLevels.applySaveState( scene, std::move( state ) );
    subLevels.instantiateRestoredSubLevels();
    Util::stream( scene, viewer );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( objects, "Annex/Near" ) );
    SW_EXPECT_NEAR( 104.0f, Util::worldPosition( objects, "Annex/Near" )._x, 0.01f );
}

SW_TEST_FILE_END()

#include "TestSceneSubLevel.cpp.gen.inl"
