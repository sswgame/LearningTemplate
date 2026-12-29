#include "pch.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerGameActions.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Game/Framework/Runtime/Character/AI/BehaviorTreeAssetTestAccess.h"

SW_TEST_FILE_BEGIN( TestAIControllerTree )

using namespace sw;

// AIControllerTreeTest — AI 조종자의 판단을 데이터 트리로 옮긴 모양(nogpu): 동작 `ai.*` · `blackboard.add` · `blackboard.copy` 가 블랙보드 값으로 조종자의 목표를 정하고,
// 판단마다 루트부터 다시 고르는 트리가 옛 상태 기계 `switch` 와 같은 결과를 낸다. 칸이 틀린 트리는 읽기 오류다.

namespace
{
    struct XTestUtil
    {
        static constexpr BlackboardKey<float3>  kTargetPositionKey{ "TargetPosition" };
        static constexpr BlackboardKey<float32> kTargetDistanceKey{ "TargetDistance" };
        static constexpr BlackboardKey<float3>  kGoalKey{ "Goal" };
        static constexpr BlackboardKey<float3>  kSelfKey{ "Self" };
        static constexpr BlackboardKey<float3>  kThreatKey{ "Threat" };
        static constexpr BlackboardKey<float3>  kSpotKey{ "Spot" };
        static constexpr BlackboardKey<float3>  kStandKey{ "Stand" };
        static constexpr BlackboardKey<float32> kCountKey{ "Count" };

        /** @brief 아레나 근접 적 트리(`game/definitions/ability_arena/ai/grunt.bt.xml`)와 같은 모양입니다. */
        static constexpr const utf8* kGruntTree = R"XML(<BehaviorTree>
  <Selector name="Grunt">
    <Sequence name="NoTarget">
      <Condition test="!hasBlackboard(TargetPosition)"/>
      <Action task="ai.state" state="Idle"/>
      <Action task="ai.stop"/>
      <Action task="ai.clearFocus"/>
    </Sequence>
    <Sequence name="Fight">
      <Action task="ai.focus" key="TargetPosition"/>
      <Selector name="Approach">
        <Sequence name="Chase">
          <Condition test="blackboard(TargetDistance) > 1.4"/>
          <Action task="ai.state" state="Chase"/>
          <Action task="ai.moveTo" key="TargetPosition"/>
        </Sequence>
        <Sequence name="Strike">
          <Action task="ai.state" state="Strike"/>
          <Action task="ai.stop"/>
        </Sequence>
      </Selector>
    </Sequence>
  </Selector>
</BehaviorTree>)XML";

        /** @brief 장면의 조종자 칸처럼 데이터 키 `InHazard`(참거짓)를 적은 글입니다. */
        static constexpr const utf8* kHazardKeyXML = R"XML(<AIControllerComponent>
  <_listBlackboardKey>
    <BlackboardKeyDeclaration _name="InHazard" _type="Bool"/>
  </_listBlackboardKey>
</AIControllerComponent>)XML";

        /** @brief 조종자를 칸으로 넘겨 트리를 한 번 돌립니다(조종자의 `think` 와 같은 문맥). */
        static ActionResult tickOnce( const BehaviorTree& tree, AIControllerComponent& controller, BehaviorTreeRunner& runner )
        {
            GameplayContext world;
            world.set<AIControllerSlot>( &controller );
            runner.initialize( &tree );
            runner.setGameplayContext( world );
            return runner.tick( controller.getBlackboard(), &controller, 0.1f );
        }
    };
} // namespace

/** @brief [AIControllerTreeTest] 블랙보드 거리로 쫓기와 때리기를 고르고, 대상이 없으면 멈춘다 — 옛 `ArenaEnemyAIComponent::think` 의 갈래와 같다 */
SW_TEST_CASE( AIControllerTreeTest, TreeChoosesChaseOrStrikeFromTheBlackboard )
{
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset, XTestUtil::kGruntTree, "grunt.bt.xml", source ) );

    GameObject controllerOwner;
    AIControllerComponent controller{ controllerOwner };
    BehaviorTreeRunner    runner;
    Blackboard&           blackboard = controller.getBlackboard();
    blackboard.declare( XTestUtil::kTargetPositionKey, XTestUtil::kTargetDistanceKey );
    blackboard.set( XTestUtil::kTargetPositionKey, float3{ 5.0f, 0.0f, 0.0f } );
    blackboard.set( XTestUtil::kTargetDistanceKey, 5.0f );
    SW_EXPECT_TRUE( XTestUtil::tickOnce( asset.getTree(), controller, runner ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( controller.getStateName() == hashed_string( "Chase" ) );
    SW_EXPECT_TRUE( controller.hasDestination() );
    SW_EXPECT_TRUE( ( controller.getDestination() == float3{ 5.0f, 0.0f, 0.0f } ) );

    blackboard.set( XTestUtil::kTargetDistanceKey, 1.0f );
    (void)XTestUtil::tickOnce( asset.getTree(), controller, runner );
    SW_EXPECT_TRUE( controller.getStateName() == hashed_string( "Strike" ) );
    SW_EXPECT_FALSE( controller.hasDestination() );

    blackboard.clearValue( XTestUtil::kTargetPositionKey );
    (void)XTestUtil::tickOnce( asset.getTree(), controller, runner );
    SW_EXPECT_TRUE( controller.getStateName() == hashed_string( "Idle" ) );
}

/** @brief [AIControllerTreeTest] `ai.moveTo` 는 목표가 걸린 목적지에서 `repathDistance` 안이면 다시 걸지 않고, `ai.moveAway` 는 수평으로 반대쪽에 선다 */
SW_TEST_CASE( AIControllerTreeTest, MoveActionsKeepOrReplaceTheDestination )
{
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              chase;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( chase, R"(<BehaviorTree><Action task="ai.moveTo" key="Goal" repathDistance="0.5"/></BehaviorTree>)", "chase.bt.xml", source ) );
    GameObject            controllerOwner;
    AIControllerComponent controller{ controllerOwner };
    BehaviorTreeRunner    runner;
    Blackboard&           blackboard = controller.getBlackboard();
    blackboard.declare( XTestUtil::kGoalKey, XTestUtil::kSelfKey, XTestUtil::kThreatKey );
    blackboard.set( XTestUtil::kGoalKey, float3{ 2.0f, 0.0f, 0.0f } );
    (void)XTestUtil::tickOnce( chase.getTree(), controller, runner );
    blackboard.set( XTestUtil::kGoalKey, float3{ 2.3f, 0.0f, 0.0f } );
    (void)XTestUtil::tickOnce( chase.getTree(), controller, runner );
    SW_EXPECT_TRUE( ( controller.getDestination() == float3{ 2.0f, 0.0f, 0.0f } ) ); // 0.3 m 는 다시 걸 만큼 움직이지 않았다
    blackboard.set( XTestUtil::kGoalKey, float3{ 3.0f, 0.0f, 0.0f } );
    (void)XTestUtil::tickOnce( chase.getTree(), controller, runner );
    SW_EXPECT_TRUE( ( controller.getDestination() == float3{ 3.0f, 0.0f, 0.0f } ) );

    BehaviorTreeAsset retreat;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( retreat, R"(<BehaviorTree><Action task="ai.moveAway" from="Self" away="Threat" distance="5"/></BehaviorTree>)", "retreat.bt.xml", source ) );
    blackboard.set( XTestUtil::kSelfKey, float3{ 0.0f, 1.0f, 0.0f } );
    blackboard.set( XTestUtil::kThreatKey, float3{ 0.0f, 3.0f, 2.0f } );
    (void)XTestUtil::tickOnce( retreat.getTree(), controller, runner );
    SW_EXPECT_TRUE( ( controller.getDestination() == float3{ 0.0f, 1.0f, -5.0f } ) ); // 높이 차는 보지 않는다
}

/** @brief [AIControllerTreeTest] `ai.arrive` 는 허용 거리 안이면 멈추고 성공, 밖이면 그리로 가며 실패한다(뒤따르는 잎을 돌리지 않는다) */
SW_TEST_CASE( AIControllerTreeTest, ArriveSucceedsOnlyOnTheSpot )
{
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset,
                                                                        R"(<BehaviorTree><Sequence><Action task="ai.arrive" key="Spot" self="Self" tolerance="0.2"/><Action task="ai.state" state="Use"/></Sequence></BehaviorTree>)", "arrive.bt.xml", source ) );
    GameObject            controllerOwner;
    AIControllerComponent controller{ controllerOwner };
    BehaviorTreeRunner    runner;
    Blackboard&           blackboard = controller.getBlackboard();
    blackboard.declare( XTestUtil::kSpotKey, XTestUtil::kSelfKey );
    blackboard.set( XTestUtil::kSpotKey, float3{ 1.0f, 0.0f, 0.0f } );
    blackboard.set( XTestUtil::kSelfKey, float3{ 0.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( XTestUtil::tickOnce( asset.getTree(), controller, runner ) == ActionResult::Failed );
    SW_EXPECT_TRUE( controller.hasDestination() );
    SW_EXPECT_TRUE( controller.getStateName().empty() );
    blackboard.set( XTestUtil::kSelfKey, float3{ 0.9f, 5.0f, 0.0f } );
    SW_EXPECT_TRUE( XTestUtil::tickOnce( asset.getTree(), controller, runner ) == ActionResult::Succeeded );
    SW_EXPECT_FALSE( controller.hasDestination() );
    SW_EXPECT_TRUE( controller.getStateName() == hashed_string( "Use" ) );
}

/** @brief [AIControllerTreeTest] `blackboard.add` 는 수에 더하고(없는 키는 실패), `blackboard.copy` 는 종류째 옮긴다 */
SW_TEST_CASE( AIControllerTreeTest, BlackboardAddAndCopy )
{
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset,
                                                                        R"(<BehaviorTree><Sequence><Action task="blackboard.add" key="Count" value="-1"/><Action task="blackboard.copy" from="Spot" to="Stand"/></Sequence></BehaviorTree>)", "board.bt.xml",
                                                                        source ) );
    GameObject            controllerOwner;
    AIControllerComponent controller{ controllerOwner };
    BehaviorTreeRunner    runner;
    Blackboard&           blackboard = controller.getBlackboard();
    blackboard.declare( XTestUtil::kCountKey, XTestUtil::kSpotKey, XTestUtil::kStandKey );
    SW_EXPECT_TRUE( XTestUtil::tickOnce( asset.getTree(), controller, runner ) == ActionResult::Failed ); // Count 가 없다
    blackboard.set( XTestUtil::kCountKey, 6.0f );
    blackboard.set( XTestUtil::kSpotKey, float3{ 1.0f, 2.0f, 3.0f } );
    SW_EXPECT_TRUE( XTestUtil::tickOnce( asset.getTree(), controller, runner ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( blackboard.get( XTestUtil::kCountKey ) == sw::optional<float32>( 5.0f ) );
    SW_EXPECT_TRUE( ( blackboard.get( XTestUtil::kStandKey ) == sw::optional<float3>( float3{ 1.0f, 2.0f, 3.0f } ) ) );
}

/** @brief [AIControllerTreeTest] 데이터로 선언한 키는 로드 뒤 블랙보드에 있어 존 모듈 길(`setNumberByName`)이 쓰고, 풀 반환 뒤에도 선언이 남는다 */
SW_TEST_CASE( AIControllerTreeTest, DataDeclaredKeyIsWritableByName )
{
    GameObject controllerOwner;
    AIControllerComponent controller{ controllerOwner };
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( &controller, *AIControllerComponent::StaticType(), XTestUtil::kHazardKeyXML ).isRead() );
    const hashed_string key( "InHazard" );
    SW_EXPECT_TRUE( controller.getBlackboard().getDeclaredType( key ) == BlackboardValueType::None ); // 선언은 로드 뒤 처리에서 붙는다
    controller.onPostLoad();
    Blackboard& blackboard = controller.getBlackboard();
    SW_REQUIRE_TRUE( blackboard.getDeclaredType( key ) == BlackboardValueType::Bool ); // 존 모듈은 선언한 키에만 쓴다(`isListened`)
    SW_EXPECT_TRUE( blackboard.setNumberByName( key, 1.0f ) );
    const BlackboardValue* pValue = blackboard.findValue( key );
    SW_REQUIRE_TRUE( pValue != nullptr );
    SW_EXPECT_TRUE( pValue->_type == BlackboardValueType::Bool );
    SW_EXPECT_TRUE( pValue->computeNumeric() == 1.0f ); // 감시 값 `AI.Blackboard` 가 equals="1" 로 견주는 수
    SW_EXPECT_TRUE( controller.resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_TRUE( blackboard.getDeclaredType( key ) == BlackboardValueType::Bool );
    SW_EXPECT_TRUE( blackboard.findValue( key )->_type == BlackboardValueType::None );
}

/** @brief [AIControllerTreeTest] 데이터 키가 코드(파생 생성자)가 선언한 같은 이름과 종류가 다르면 오류이고, 코드 선언이 남는다 */
SW_TEST_CASE( AIControllerTreeTest, DataKeyTypeConflictWithCodeIsAnError )
{
    static constexpr BlackboardKey<float32> kCodeHazardKey{ "InHazard" };
    GameObject controllerOwner;
    AIControllerComponent                   controller{ controllerOwner };
    controller.getBlackboard().declare( kCodeHazardKey );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( &controller, *AIControllerComponent::StaticType(), XTestUtil::kHazardKeyXML ).isRead() );
    SW_EXPECT_LOG( "Blackboard.KeyTypeConflict" );
    {
        const test::ScopedAssertCapture capture;
        controller.onPostLoad();
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_TRUE( capture.getCount() == 1 );
    }
    SW_EXPECT_TRUE( controller.getBlackboard().getDeclaredType( hashed_string( "InHazard" ) ) == BlackboardValueType::Float );
}

/** @brief [AIControllerTreeTest] 조종자 칸이 없는 실행기(지휘관 · 스케줄)에서 `ai.*` 는 실패이고 조건 `aiHasDestination` 은 거짓이다 */
SW_TEST_CASE( AIControllerTreeTest, ActionsFailWithoutAController )
{
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset, R"(<BehaviorTree><Selector><Condition test="aiHasDestination"/><Action task="ai.stop"/></Selector></BehaviorTree>)", "bare.bt.xml", source ) );
    BehaviorTreeRunner runner;
    runner.initialize( &asset.getTree() );
    Blackboard blackboard;
    SW_EXPECT_TRUE( runner.tick( blackboard, nullptr, 0.1f ) == ActionResult::Failed );
}

/** @brief [AIControllerTreeTest] 필수 칸이 빠진 `ai.*` 잎은 읽기 오류다 — 트리를 읽지 않는다(기본 키로 바꾸지 않는다) */
SW_TEST_CASE( AIControllerTreeTest, MissingRequiredFieldIsALoadError )
{
    test::MapDataInheritanceSource source;
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    BehaviorTreeAsset broken;
    SW_EXPECT_FALSE( BehaviorTreeAssetTestAccess::loadFromDetachedText( broken, R"(<BehaviorTree><Action task="ai.moveTo"/></BehaviorTree>)", "broken.bt.xml", source ) );
}

SW_TEST_FILE_END()
