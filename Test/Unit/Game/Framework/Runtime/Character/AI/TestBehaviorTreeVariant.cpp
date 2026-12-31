#include "pch.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeNodeData.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Game/Framework/Runtime/Character/AI/BehaviorTreeAssetTestAccess.h"

SW_TEST_FILE_BEGIN( TestBehaviorTreeVariant )

using namespace sw;

// BehaviorTreeVariantTest — 행동 트리 데이터의 공통 조건 · 동작(조건식 · 등록된 동작)와 변형(`_base` 가지 교체 · SubTree 펼침 · 슬롯)을 값으로 본다(nogpu).

namespace
{
    struct XTestUtil
    {
        /** @brief 트리의 `flag.set` 잎이 쓰는 플래그를 선언합니다(선언되지 않은 이름은 읽기 오류다). */
        static void declareFlags() { test::TestRunner::declareTestFlags( { "rested", "shouted", "slept", "fought" } ); }

        static constexpr const utf8* kBaseTree = R"XML(<BehaviorTree>
  <Selector id="root" name="Root">
    <Sequence id="idle">
      <Condition id="calm" test="!flag(alarm)"/>
      <Action id="rest" task="flag.set" flag="rested"/>
    </Sequence>
  </Selector>
</BehaviorTree>)XML";

        /** @brief 트리를 한 번 돌리고 플래그를 돌려줍니다. */
        static void tickOnce( const BehaviorTree& tree, GameFlags& flags )
        {
            GameplayContext world;
            world.set<GameFlagsContextKey>( &flags );
            world.set<GameFlagsWriteContextKey>( &flags );
            BehaviorTreeRunner runner;
            runner.initialize( &tree );
            runner.setGameplayContext( world );
            Blackboard blackboard;
            (void)runner.tick( blackboard, nullptr, 0.0f ); // 결과는 플래그로 본다
        }
    };
} // namespace

/** @brief [BehaviorTreeVariantTest] 데이터 트리의 조건 잎과 작업 잎은 공통 조건 · 동작다 — 같은 플래그 표를 읽고 쓴다 */
SW_TEST_CASE( BehaviorTreeVariantTest, LeavesUseSharedConditions )
{
    XTestUtil::declareFlags();
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset, XTestUtil::kBaseTree, "base.bt.xml", source ) );
    GameFlags flags;
    XTestUtil::tickOnce( asset.getTree(), flags );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "rested" ) ) );

    GameFlags alarmed;
    alarmed.setFlag( sw::test::TestRunner::declareTestFlag( "alarm" ) );
    XTestUtil::tickOnce( asset.getTree(), alarmed );
    SW_EXPECT_EQUAL( 0, alarmed.getFlag( sw::test::TestRunner::declareTestFlag( "rested" ) ) );
}

/** @brief [BehaviorTreeVariantTest] `_base` 트리에서 `id` 가 같은 노드만 바꾸고 새 가지를 앞에 끼운다. 모르는 동작은 로드 오류다 */
SW_TEST_CASE( BehaviorTreeVariantTest, BaseTreeReplacesBranchByID )
{
    XTestUtil::declareFlags();
    test::MapDataInheritanceSource source;
    source.add( "base.bt.xml", XTestUtil::kBaseTree );
    constexpr const utf8* kChild = R"XML(<BehaviorTree _base="base.bt.xml">
  <Selector id="root">
    <Action id="shout" task="flag.set" flag="shouted" _before="idle"/>
    <Sequence id="idle">
      <Action id="rest" task="flag.set" flag="slept"/>
    </Sequence>
  </Selector>
</BehaviorTree>)XML";
    BehaviorTreeAsset     asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset, kChild, "child.bt.xml", source ) );
    GameFlags flags;
    XTestUtil::tickOnce( asset.getTree(), flags );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "shouted" ) ) ); // 앞에 끼운 가지가 먼저 성공했다
    SW_EXPECT_EQUAL( 0, flags.getFlag( sw::test::TestRunner::declareTestFlag( "rested" ) ) );

    SW_EXPECT_LOG( "BehaviorTreeAsset.NamesUnknownTaskRegistered" );
    BehaviorTreeAsset broken;
    SW_EXPECT_FALSE( BehaviorTreeAssetTestAccess::loadFromDetachedText( broken, R"(<BehaviorTree><Action task="no.such.action"/></BehaviorTree>)", "broken.bt.xml", source ) );
}

/** @brief [BehaviorTreeVariantTest] `<SubTree tree>` 는 읽을 때 펼치고 자기 자신을 넣으면 오류다. `<SubTree slot>` 은 러너가 채운 트리를 돌린다 */
SW_TEST_CASE( BehaviorTreeVariantTest, SubTreeExpandsAndSlotsFill )
{
    XTestUtil::declareFlags();
    test::MapDataInheritanceSource source;
    source.add( "rest.bt.xml", R"(<BehaviorTree><Action task="flag.set" flag="rested"/></BehaviorTree>)" );
    source.add( "loop.bt.xml", R"(<BehaviorTree><Sequence><SubTree tree="loop.bt.xml"/></Sequence></BehaviorTree>)" );

    BehaviorTreeAsset expanded;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( expanded, R"(<BehaviorTree><Sequence><SubTree tree="rest.bt.xml"/></Sequence></BehaviorTree>)", "host.bt.xml", source ) );
    SW_EXPECT_EQUAL( 2, expanded.getTree().getNodeCount() ); // 펼친 노드가 그 자리에 있다 — 실행에는 하위 트리 노드가 없다
    GameFlags flags;
    XTestUtil::tickOnce( expanded.getTree(), flags );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "rested" ) ) );

    SW_EXPECT_LOG( "BehaviorTreeAsset.SubTreeCycle" );
    BehaviorTreeAsset cycle;
    SW_EXPECT_FALSE( BehaviorTreeAssetTestAccess::loadFromDetachedText( cycle, R"(<BehaviorTree><SubTree tree="loop.bt.xml"/></BehaviorTree>)", "cycle.bt.xml", source ) );

    BehaviorTreeAsset host;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( host, R"(<BehaviorTree><Sequence><SubTree slot="combat"/></Sequence></BehaviorTree>)", "slot.bt.xml", source ) );
    BehaviorTreeAsset fill;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( fill, R"(<BehaviorTree><Action task="flag.set" flag="fought"/></BehaviorTree>)", "fill.bt.xml", source ) );
    GameFlags       slotFlags;
    GameplayContext world;
    world.set<GameFlagsContextKey>( &slotFlags );
    world.set<GameFlagsWriteContextKey>( &slotFlags );
    BehaviorTreeRunner runner;
    runner.initialize( &host.getTree() );
    runner.setGameplayContext( world );
    runner.setSlotTree( "combat", &fill.getTree() );
    Blackboard blackboard;
    SW_EXPECT_TRUE( runner.tick( blackboard, nullptr, 0.0f ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 1, slotFlags.getFlag( sw::test::TestRunner::declareTestFlag( "fought" ) ) );
}

/** @brief [BehaviorTreeVariantTest] 잎과 `<SubTree tree>` 아래에 적은 노드는 돌지 않으므로 읽기 오류다. 결함: `<SubTree tree>` 는 펼친 트리만 읽고 적힌 자식을 말없이 버렸다 */
SW_TEST_CASE( BehaviorTreeVariantTest, LeavesRefuseChildNodes )
{
    XTestUtil::declareFlags();
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    test::MapDataInheritanceSource source;
    source.add( "rest.bt.xml", R"(<BehaviorTree><Action task="flag.set" flag="rested"/></BehaviorTree>)" );
    BehaviorTreeAsset leaf;
    SW_EXPECT_FALSE( BehaviorTreeAssetTestAccess::loadFromDetachedText( leaf, R"(<BehaviorTree><Wait duration="1"><Action task="flag.set" flag="rested"/></Wait></BehaviorTree>)", "leaf.bt.xml", source ) );
    BehaviorTreeAsset subTree;
    SW_EXPECT_FALSE( BehaviorTreeAssetTestAccess::loadFromDetachedText( subTree, R"(<BehaviorTree><SubTree tree="rest.bt.xml"><Wait duration="1"/></SubTree></BehaviorTree>)", "subtree.bt.xml", source ) );
}

/**
 * @brief [BehaviorTreeVariantTest] 종류마다 읽고 쓰는 칸 구조체는 종류 목록의 칸에서 온다 — 시간 칸을 쓰는 셋은 같은 구조체, 칸이 없는 종류는 빈 구조체
 * @details 변이: `BehaviorNodeType` 열거자 값의 칸 구조체가 바뀌면 그 종류의 칸을 찾지 못한다.
 */
SW_TEST_CASE( BehaviorTreeVariantTest, NodeParamsFollowTheTypeList )
{
    BehaviorTreeNodeData data;
    for ( const BehaviorNodeType type : { BehaviorNodeType::Cooldown, BehaviorNodeType::TimeLimit, BehaviorNodeType::Wait } )
    {
        BehaviorTreeXML::resetNodeProperties( type, data );
        SW_EXPECT_TRUE( data._type == type );
        SW_EXPECT_TRUE( data._params.find<BehaviorTimedParams>() != nullptr );
    }
    BehaviorTreeXML::resetNodeProperties( BehaviorNodeType::Selector, data );
    SW_EXPECT_TRUE( data._params.find<BehaviorSelectorParams>() != nullptr );
    BehaviorTreeXML::resetNodeProperties( BehaviorNodeType::MoveTo, data );
    SW_EXPECT_TRUE( data._params.find<BehaviorMoveToParams>() != nullptr );
    for ( const BehaviorNodeType type : { BehaviorNodeType::Sequence, BehaviorNodeType::Inverter, BehaviorNodeType::ForceSuccess } )
    {
        BehaviorTreeXML::resetNodeProperties( type, data );
        SW_EXPECT_TRUE( data._params.find<EmptyParams>() != nullptr );
    }
}

SW_TEST_FILE_END()
