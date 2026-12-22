// AnimationGraphAsset — 원소 스키마(AnimationGraphParams.h)로 읽고 쓰기: 왕복, 기본값 생략, 열거자 이름, 칸 오류(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestAnimationGraphAsset )

namespace
{
    /** @brief 노드 · 블렌드 스페이스 · 포즈 노드 · 조건 링크 · inertialization 링크 · 마스크 · 레이어 · 주석을 모두 쓰는 그래프입니다. */
    constexpr sw::string_view kGraph = "<AnimationGraphAsset entry=\"Idle\">"
                                       "<parameters><parameter name=\"Speed\" kind=\"Float\"/><parameter name=\"Direction\" kind=\"Float\"/>"
                                       "<parameter name=\"WaveWeight\" kind=\"Float\" value=\"0.5\"/><parameter name=\"Hit\" kind=\"Trigger\"/><parameter name=\"AimWeight\" kind=\"Float\"/></parameters>"
                                       "<nodes>"
                                       "<node id=\"1\" name=\"Idle\" x=\"40\" y=\"40\" loopMode=\"Loop\"/>"
                                       "<node id=\"2\" name=\"Move\" sync_group=\"Feet\"><blend_space x=\"Speed\" y=\"Direction\" min_x=\"0\" max_x=\"4\" min_y=\"0\" max_y=\"1\" notify=\"HighestWeight\"><samples>"
                                       "<sample clip=\"Walk\" x=\"1\"/><sample clip=\"Run\" x=\"4\" y=\"1\"/><sample clip=\"Strafe\" x=\"1\" y=\"1\"/></samples></blend_space></node>"
                                       "<node id=\"3\" name=\"Wave\"><pose_node type=\"BlendPoses\" weight=\"WaveWeight\"><inputs><item>Idle</item><item>Hello</item></inputs></pose_node></node>"
                                       "</nodes>"
                                       "<links>"
                                       "<link id=\"1\" from=\"1\" to=\"2\" blend=\"0.2\"><condition param=\"Speed\" op=\"GreaterEqual\" value=\"0.5\"/></link>"
                                       "<link id=\"2\" from=\"2\" to=\"1\" blend_mode=\"Inertialization\" halfLife=\"0.1\"><trigger param=\"Hit\"/></link>"
                                       "</links>"
                                       "<bone_masks><bone_mask name=\"Upper\"><roots><entry bone=\"spine\" weight=\"1\"/></roots></bone_mask></bone_masks>"
                                       "<layers><layer name=\"Aim\" clip=\"AimPose\" mask=\"Upper\" weight=\"0.5\" blend=\"Additive\" loopMode=\"Once\" weight_param=\"AimWeight\"/></layers>"
                                       "<comments><comment id=\"1\" text=\"Locomotion\" position=\"10 20\"/></comments>"
                                       "</AnimationGraphAsset>";

    /** @brief 차이 파일의 부모입니다. 상태 둘 · 전이 하나 · 레이어 둘(클립 · 슬롯)입니다. */
    constexpr sw::string_view kBaseGraph = "<AnimationGraphAsset entry=\"Idle\">"
                                           "<parameters><parameter name=\"Speed\" kind=\"Float\"/></parameters>"
                                           "<nodes><node id=\"1\" name=\"Idle\" loopMode=\"Loop\"/><node id=\"2\" name=\"Move\"><blend_space x=\"Speed\" min_x=\"0\" max_x=\"1\"><samples><sample clip=\"Walk\" x=\"1\"/></samples></blend_space></node></nodes>"
                                           "<links><link id=\"1\" from=\"1\" to=\"2\" blend=\"0.2\"><condition param=\"Speed\" op=\"Greater\" value=\"0.5\"/></link></links>"
                                           "<layers><layer name=\"Breath\" clip=\"Breathe\" weight=\"0.5\" blend=\"Additive\"/><layer name=\"Upper\" slot=\"UpperBody\" weight=\"1\" blend=\"Override\"/></layers>"
                                           "</AnimationGraphAsset>";

    struct AnimationGraphTestUtil
    {
        /** @brief 부모 파일을 쓰고 @p pChildBody 를 그 자식으로 읽습니다. */
        static bool parseChild( sw::AnimationGraphAsset& outGraph, const sw::test::ScopedScratchDomain& domain, const utf8* pChildBody )
        {
            SW_EXPECT_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "base.animgraph.xml" ), sw::string{ kBaseGraph } ).has_value() );
            const sw::string                                 baseID = sw::test::ScopedScratchDomain::makeID( "base.animgraph.xml" ).str();
            sw::StringBuilder<sw::constant::buffer::kMax256> xml;
            xml.appendFormat( "<AnimationGraphAsset _base=\"%#\">%#</AnimationGraphAsset>", baseID, pChildBody );
            return outGraph.loadFromDetachedText( xml.view() );
        }
    };
} // namespace

/**
 * @brief [AnimationGraphAssetTest] 원소마다의 칸을 스키마로 읽는다 — 열거자 이름 · 불리언 · 적지 않은 칸의 기본값
 */
SW_TEST_CASE( AnimationGraphAssetTest, ReadsElementsThroughSchemas )
{
    sw::AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kGraph ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, graph._listNode.size() );
    SW_EXPECT_TRUE( graph._listNode[0]._loopMode == sw::optional<sw::LoopMode>( sw::LoopMode::Loop ) );
    SW_EXPECT_FALSE( graph._listNode[1]._loopMode.has_value() );                  // 적지 않음 — 값이 없다
    SW_EXPECT_TRUE( graph._listNode[1]._position == sw::float2( 40.0f, 40.0f ) ); // 적지 않은 자리는 스키마 기본값
    SW_EXPECT_TRUE( graph._listNode[1]._blendSpace._notifyMode == sw::AnimationBlendSpaceNotifyMode::HighestWeight );
    SW_EXPECT_EQUAL( uint32{ 3 }, graph._listNode[1]._blendSpace._space.getSampleCount() );
    SW_EXPECT_TRUE( graph._listNode[2]._poseNode._type == sw::hashed_string( "BlendPoses" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listLink.size() );
    SW_EXPECT_TRUE( graph._listLink[0]._condition == sw::AnimationConditionKind::Compare );
    SW_EXPECT_TRUE( graph._listLink[0]._compare == sw::CompareOp::GreaterEqual );
    SW_EXPECT_TRUE( graph._listLink[1]._condition == sw::AnimationConditionKind::Trigger );
    SW_EXPECT_TRUE( graph._listLink[1]._parameter == sw::hashed_string( "Hit" ) );
    SW_EXPECT_FALSE( graph._listLink[1]._blend.has_value() ); // 적지 않음 — 플레이어 기본값
    SW_EXPECT_TRUE( graph._listLink[1]._blendMode == sw::AnimationBlendMode::Inertialization );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listLayer.size() );
    SW_EXPECT_TRUE( graph._listLayer[0]._blend == sw::AnimationLayerBlend::Additive );
    SW_EXPECT_TRUE( graph._listLayer[0]._loopMode == sw::LoopMode::Once );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listComment.size() );
    SW_EXPECT_TRUE( graph._listComment[0]._size == sw::float2( 320.0f, 200.0f ) );
}

/**
 * @brief [AnimationGraphAssetTest] 쓴 글을 다시 읽으면 같은 글이고, 기본값은 쓰지 않는다
 */
SW_TEST_CASE( AnimationGraphAssetTest, WriteReadRoundTrips )
{
    sw::AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kGraph ) );
    const sw::string        written = graph.toXML();
    sw::AnimationGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( written ) );
    SW_EXPECT_EQUAL( written, reread.toXML() );
    SW_EXPECT_TRUE( written.find( "blend_mode=\"Crossfade\"" ) == sw::string::npos ); // 기본 전이 방식은 생략
    SW_EXPECT_TRUE( written.find( "op=\"GreaterEqual\"" ) != sw::string::npos );
    SW_EXPECT_TRUE( written.find( "<trigger param=\"Hit\"" ) != sw::string::npos );
    SW_EXPECT_TRUE( written.find( "<AnimationGraphAsset entry=\"Idle\">" ) != sw::string::npos );

    // 적은 0(바로 바꾼다)은 칸의 기본값이어도 쓴다. 빼면 다시 읽을 때 플레이어 기본값이 된다.
    graph._listLink[0]._blend = sw::Duration::zero();
    sw::AnimationGraphAsset instant;
    SW_REQUIRE_TRUE( instant.loadFromDetachedText( graph.toXML() ) );
    SW_EXPECT_TRUE( instant._listLink[0]._blend == sw::Duration::zero() );
    SW_EXPECT_FALSE( instant._listLink[1]._blend.has_value() );
}

/**
 * @brief [AnimationGraphAssetTest] 모르는 속성 · 빠진 필수 · 범위 밖 값은 그래프를 읽지 않는다
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsFieldErrors )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"A\"><nodes><node id=\"1\" name=\"A\" colour=\"red\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><nodes><node name=\"A\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><layers><layer name=\"L\" clip=\"C\" weight=\"2\" blend=\"Override\"/></layers></AnimationGraphAsset>" ) );
    SW_EXPECT_TRUE( graph._listNode.empty() );
}

/**
 * @brief [AnimationGraphAssetTest] 애니메이션 커서가 못 하는 왕복은 노드와 레이어 모두 읽을 때 거절한다
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsPingPongLoopMode )
{
    SW_EXPECT_LOG( "AnimationGraphAsset.LoopModePingPong" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"A\"><nodes><node id=\"1\" name=\"A\" loopMode=\"PingPong\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><layers><layer name=\"L\" clip=\"C\" weight=\"1\" blend=\"Override\" loopMode=\"PingPong\"/></layers></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 상태 이름이 겹치면 로드 오류다 — 이름이 상태를 찾는 열쇠라 뒤 상태는 진입 · 전이에서 찾을 수 없다
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsRepeatedNodeNames )
{
    SW_EXPECT_LOG( "AnimationGraphAsset.NodeNameRepeats" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"A\"><nodes><node id=\"1\" name=\"A\"/><node id=\"2\" name=\"A\"/></nodes></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 이름 없는 상태는 로드 오류다 — 빈 이름은 겹침 검사를 지나도 진입 · 재생이 그 상태를 찾을 길이 없다
 * @details 변이: `loadNodes` 의 빈 이름 검사를 빼면 이름 없는 둘째 노드가 읽혀 단언이 진다.
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsEmptyNodeName )
{
    SW_EXPECT_LOG( "AnimationGraphAsset.NodeNameEmpty" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"A\"><nodes><node id=\"1\" name=\"A\"/><node id=\"2\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"A\"><nodes><node id=\"1\" name=\"A\"/><node id=\"2\" name=\"\"/></nodes></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 포즈 노드의 `<inputs>` 는 `<item>` 만 받는다 — 다른 태그의 글을 입력 이름으로 읽지 않는다
 */
SW_TEST_CASE( AnimationGraphAssetTest, PoseNodeInputsHoldOnlyItems )
{
    SW_EXPECT_LOG( "AnimationGraphAsset.UnexpectedElement" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Idle\"><parameters><parameter name=\"W\" kind=\"Float\"/></parameters><nodes><node id=\"1\" name=\"Idle\"/>"
                                                 "<node id=\"2\" name=\"Wave\"><pose_node type=\"BlendPoses\" weight=\"W\"><inputs><item>Idle</item><input>Hello</input></inputs></pose_node></node>"
                                                 "</nodes></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 진입 노드는 루트의 `entry` 로 적는다 — 노드가 있는데 비었거나 없는 노드를 가리키면 로드 오류이고, 들어오는 링크로 추정하지 않는다
 * @details 변이: 옛 추정(들어오는 링크 없는 첫 노드)으로 돌리면 kGraph 의 진입이 Wave 가 되어 진다.
 */
SW_TEST_CASE( AnimationGraphAssetTest, EntryNodeIsDeclared )
{
    sw::AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kGraph ) );
    SW_REQUIRE_TRUE( graph.findEntryNode() != nullptr );
    SW_EXPECT_EQUAL( sw::string{ "Idle" }, graph.findEntryNode()->_name );

    SW_EXPECT_LOG( "AnimationGraphAsset.EntryMissing" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><nodes><node id=\"1\" name=\"Idle\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.EntryUnknown" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Walk\"><nodes><node id=\"1\" name=\"Idle\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_EQUAL( sw::string{ "Idle" }, graph._entryNode ); // 진 읽기는 앞 그래프를 그대로 둔다

    // 노드 없는 그래프(파라미터 · 레이어만)는 진입이 없어도 된다.
    sw::AnimationGraphAsset empty;
    SW_REQUIRE_TRUE( empty.loadFromDetachedText( "<AnimationGraphAsset><parameters><parameter name=\"Speed\" kind=\"Float\"/></parameters></AnimationGraphAsset>" ) );
    SW_EXPECT_TRUE( empty.findEntryNode() == nullptr );
}

/**
 * @brief [AnimationGraphAssetTest] 차이 파일 — 상태는 이름, 전이는 id, 레이어는 이름으로 합친다. 적지 않은 칸은 물려받고 `blend_space` 는 통째로 바뀐다
 */
SW_TEST_CASE( AnimationGraphAssetTest, ChildMergesByKeys )
{
    const sw::test::ScopedScratchDomain domain;
    sw::AnimationGraphAsset             graph;
    SW_REQUIRE_TRUE( AnimationGraphTestUtil::parseChild( graph, domain,
                                                         "<parameters><parameter name=\"Pace\" kind=\"Float\"/></parameters>"
                                                         "<nodes><node name=\"Move\"><blend_space x=\"Pace\" min_x=\"0\" max_x=\"2\"><samples><sample clip=\"Run\" x=\"2\"/></samples></blend_space></node><node id=\"3\" name=\"Dance\"/></nodes>"
                                                         "<links><link id=\"1\" blend=\"0.4\"/><link id=\"2\" from=\"2\" to=\"3\"/></links>"
                                                         "<layers><layer name=\"Breath\" _op=\"Remove\"/><layer name=\"Upper\" weight=\"0.25\"/></layers>" ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, graph._listNode.size() );
    SW_EXPECT_EQUAL( sw::string{ "Idle" }, graph._entryNode );                                          // 루트 entry 도 물려받음
    SW_EXPECT_TRUE( graph._listNode[0]._loopMode == sw::optional<sw::LoopMode>( sw::LoopMode::Loop ) ); // 물려받음
    SW_EXPECT_EQUAL( uint32{ 2 }, graph._listNode[1]._id );                                             // 이름으로 짚었으니 id 는 물려받음
    SW_EXPECT_TRUE( graph._listNode[1]._blendSpace._parameterX == sw::hashed_string( "Pace" ) );
    SW_REQUIRE_EQUAL( uint32{ 1 }, graph._listNode[1]._blendSpace._space.getSampleCount() );
    SW_EXPECT_TRUE( graph._listNode[1]._blendSpace._space.getSamples()[0]._clipName == sw::hashed_string( "Run" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listLink.size() );
    SW_EXPECT_TRUE( graph._listLink[0]._blend == sw::Duration::fromMilliseconds( 400 ) );
    SW_EXPECT_TRUE( graph._listLink[0]._compare == sw::CompareOp::Greater ); // 조건은 물려받음
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listLayer.size() );
    SW_EXPECT_TRUE( graph._listLayer[0]._slotName == sw::hashed_string( "UpperBody" ) );
    SW_EXPECT_EQUAL( 0.25f, graph._listLayer[0]._weight );
}

/**
 * @brief [AnimationGraphAssetTest] 빈 조건 원소는 물려받은 조건을 비워 "끝나면 다음" 이 되고, 클립 레이어를 슬롯으로 바꾸려면 `_op="Replace"` 다
 */
SW_TEST_CASE( AnimationGraphAssetTest, ChildClearsConditionAndReplacesLayer )
{
    const sw::test::ScopedScratchDomain domain;
    sw::AnimationGraphAsset             graph;
    SW_REQUIRE_TRUE( AnimationGraphTestUtil::parseChild( graph, domain,
                                                         "<links><link id=\"1\"><condition/></link></links>"
                                                         "<layers><layer name=\"Breath\" _op=\"Replace\" slot=\"Chest\" weight=\"1\" blend=\"Additive\"/></layers>" ) );
    SW_EXPECT_TRUE( graph._listLink[0]._condition == sw::AnimationConditionKind::None );
    SW_EXPECT_TRUE( graph._listLayer[0]._clipName.empty() );
    SW_EXPECT_TRUE( graph._listLayer[0]._slotName == sw::hashed_string( "Chest" ) );

    // 물려받은 비교 조건 위에 트리거를 더하면 둘을 함께 적은 것이라 오류다. 빈 `<condition/>` 로 비우고 바꾼다.
    // 아래 parseChild 는 그래프를 새로 읽으므로 레이어는 부모의 클립 레이어로 돌아간다(레이어 검사는 위에서 끝낸다).
    SW_EXPECT_LOG( "AnimationGraphAsset.AnimationGraphLinkBothConditions" );
    SW_EXPECT_FALSE( AnimationGraphTestUtil::parseChild( graph, domain, "<links><link id=\"1\"><trigger param=\"Hit\"/></link></links>" ) );
    SW_REQUIRE_TRUE( AnimationGraphTestUtil::parseChild( graph, domain, "<parameters><parameter name=\"Hit\" kind=\"Trigger\"/></parameters><links><link id=\"1\"><condition/><trigger param=\"Hit\"/></link></links>" ) );
    SW_EXPECT_TRUE( graph._listLink[0]._condition == sw::AnimationConditionKind::Trigger );

    SW_EXPECT_LOG( "AnimationGraphAsset.AnimationGraphRepeatsLayer" );
    SW_EXPECT_FALSE( AnimationGraphTestUtil::parseChild( graph, domain, "<layers><layer name=\"Breath\" slot=\"Chest\"/></layers>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 슬롯 레이어는 왕복하고, clip 과 slot 을 함께 적거나 둘 다 빼면 읽지 않는다
 */
SW_TEST_CASE( AnimationGraphAssetTest, LayerSlotRoundTripsAndNeedsOneSource )
{
    sw::AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kBaseGraph ) );
    SW_EXPECT_TRUE( graph.findLayer( sw::hashed_string( "Upper" ) )->_slotName == sw::hashed_string( "UpperBody" ) );
    sw::AnimationGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( graph.toXML() ) );
    SW_EXPECT_TRUE( reread.findLayer( sw::hashed_string( "Upper" ) )->_slotName == sw::hashed_string( "UpperBody" ) );

    SW_EXPECT_LOG( "AnimationGraphAsset.AnimationGraphRepeatsLayer" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><layers><layer name=\"L\" clip=\"C\" slot=\"S\" weight=\"1\" blend=\"Override\"/></layers></AnimationGraphAsset>" ) );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><layers><layer name=\"L\" weight=\"1\" blend=\"Override\"/></layers></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 부모와 어긋난 차이는 로드 오류다 — 겹치는 노드 id, 없는 노드를 가리키는 전이, 없는 상태의 삭제
 */
SW_TEST_CASE( AnimationGraphAssetTest, ChildThatDisagreesWithBaseIsRejected )
{
    const sw::test::ScopedScratchDomain domain;
    sw::AnimationGraphAsset             graph;
    SW_EXPECT_LOG( "AnimationGraphAsset.NodeIDRepeats" );
    SW_EXPECT_FALSE( AnimationGraphTestUtil::parseChild( graph, domain, "<nodes><node id=\"2\" name=\"Dance\"/></nodes>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.LinkNodeMissing" );
    SW_EXPECT_FALSE( AnimationGraphTestUtil::parseChild( graph, domain, "<links><link id=\"2\" from=\"2\" to=\"9\"/></links>" ) );
    SW_EXPECT_LOG( "DataInheritance.OpKeyMissing" );
    SW_EXPECT_FALSE( AnimationGraphTestUtil::parseChild( graph, domain, "<nodes><node name=\"Nope\" _op=\"Remove\"/></nodes>" ) );
    SW_EXPECT_TRUE( graph._listNode.empty() );
}

/**
 * @brief [AnimationGraphAssetTest] 저장은 부모와 다른 칸만 쓰고, 칸을 형식 기본값으로 되돌려 차이로 적을 수 없으면 쓰지 않는다(부모 없는 한 벌로 끊지 않는다)
 */
SW_TEST_CASE( AnimationGraphAssetTest, SaveWritesOnlyTheDifference )
{
    const sw::test::ScopedScratchDomain domain;
    sw::AnimationGraphAsset             graph;
    SW_REQUIRE_TRUE( AnimationGraphTestUtil::parseChild( graph, domain, "<links><link id=\"1\" blend=\"0.4\"/></links>" ) );

    const sw::AbsolutePath               childPath = domain.makeDiskPath( "child.animgraph.xml" );
    const sw::optional<sw::AbsolutePath> absPath   = sw::AbsolutePath::tryMake( childPath.str() );
    SW_REQUIRE_TRUE( absPath.has_value() );
    SW_REQUIRE_TRUE( graph.saveToFile( *absPath ) );
    sw::string written;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( childPath, written ).has_value() );
    SW_EXPECT_TRUE( written.find( "_base=" ) != sw::string::npos );
    SW_EXPECT_TRUE( written.find( "Breathe" ) == sw::string::npos ); // 물려받은 칸은 쓰지 않는다

    sw::AnimationGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDiskFile( childPath ) );
    SW_EXPECT_EQUAL( graph.toXML(), reread.toXML() );

    graph._listLink[0]._blend = sw::nullopt; // 적지 않음은 쓸 글이 없으므로 부모의 0.2 를 덮을 수 없다
    SW_EXPECT_LOG( "AssetSave.DeltaNotSaved" );
    SW_EXPECT_FALSE( graph.saveToFile( *absPath ) ); // 부모 없는 한 벌로 끊지 않는다
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( childPath, written ).has_value() );
    SW_EXPECT_TRUE( written.find( "_base=" ) != sw::string::npos ); // 앞 저장이 그대로 남는다
}

/**
 * @brief [AnimationGraphAssetTest] LOD 규칙(`max_lod`)은 칸이라 변형은 그 칸만 적는다 — 블렌드 스페이스 · 다른 칸은 물려받고, 적지 않은 레이어는 빈 값(항상) 이다
 */
SW_TEST_CASE( AnimationGraphAssetTest, ChildSetsOnlyLODGrades )
{
    const sw::test::ScopedScratchDomain domain;
    sw::AnimationGraphAsset             graph;
    SW_REQUIRE_TRUE( AnimationGraphTestUtil::parseChild( graph, domain, "<nodes><node name=\"Move\" max_lod=\"1\"/></nodes><layers><layer name=\"Breath\" max_lod=\"0\"/></layers>" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listNode.size() );
    SW_EXPECT_FALSE( graph._listNode[0]._maxLODGrade.has_value() );
    SW_EXPECT_EQUAL( int32{ 1 }, graph._listNode[1]._maxLODGrade.value_or( -1 ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, graph._listNode[1]._blendSpace._space.getSampleCount() ); // 블렌드 스페이스는 물려받음
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listLayer.size() );
    SW_EXPECT_EQUAL( int32{ 0 }, graph._listLayer[0]._maxLODGrade.value_or( -1 ) );
    SW_EXPECT_EQUAL( 0.5f, graph._listLayer[0]._weight ); // 다른 칸은 물려받음
    SW_EXPECT_FALSE( graph._listLayer[1]._maxLODGrade.has_value() );

    const sw::string        written = graph.toXML();
    sw::AnimationGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( written ) );
    SW_EXPECT_EQUAL( written, reread.toXML() );
    SW_EXPECT_TRUE( written.find( "max_lod=\"1\"" ) != sw::string::npos );

    // 기본값(-1)은 쓰지 않는다 — LOD 를 적지 않은 그래프의 파일은 그대로다.
    sw::AnimationGraphAsset plain;
    SW_REQUIRE_TRUE( plain.loadFromDetachedText( kGraph ) );
    SW_EXPECT_TRUE( plain.toXML().find( "max_lod" ) == sw::string::npos );
}

/**
 * @brief [AnimationGraphAssetTest] 노드의 `max_lod` 는 블렌드 스페이스 상태만 받는다 — 클립 하나인 상태에는 접을 가지가 없다
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsMaxLODOnClipState )
{
    SW_EXPECT_LOG( "AnimationGraphAsset.AnimationGraphNodeMaxLOD" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Idle\"><nodes><node id=\"1\" name=\"Idle\" max_lod=\"1\"/></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_TRUE( graph._listNode.empty() );
}

/**
 * @brief [AnimationGraphAssetTest] 2D 블렌드 스페이스의 표본이 넓이를 이루지 못하면(한 줄) 섞을 삼각형이 없어 로드 오류다
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsTwoAxisBlendSpaceWithoutArea )
{
    SW_EXPECT_LOG( "AnimationGraphAsset.BlendSpaceNoArea" );
    sw::AnimationGraphAsset graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Move\"><nodes><node id=\"1\" name=\"Move\"><blend_space x=\"Speed\" y=\"Direction\" min_x=\"0\" max_x=\"2\" min_y=\"0\" max_y=\"2\"><samples>"
                                                 "<sample clip=\"Idle\"/><sample clip=\"Walk\" x=\"1\" y=\"1\"/><sample clip=\"Run\" x=\"2\" y=\"2\"/>"
                                                 "</samples></blend_space></node></nodes></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 블렌드 스페이스 축 범위 — x 범위가 빠지거나, 2D 의 y 범위가 비거나, 표본이 범위 밖이거나, 두 표본이 겹치면 로드 오류다
 */
SW_TEST_CASE( AnimationGraphAssetTest, RejectsBlendSpaceAxisRangeErrors )
{
    sw::AnimationGraphAsset graph;
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Move\"><nodes><node id=\"1\" name=\"Move\"><blend_space x=\"Speed\"><samples>"
                                                 "<sample clip=\"Idle\"/><sample clip=\"Walk\" x=\"1\"/></samples></blend_space></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.BlendSpaceAxisRange" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Move\"><nodes><node id=\"1\" name=\"Move\"><blend_space x=\"Speed\" y=\"Direction\" min_x=\"0\" max_x=\"1\"><samples>"
                                                 "<sample clip=\"Idle\"/><sample clip=\"Walk\" x=\"1\"/><sample clip=\"Run\" x=\"1\" y=\"1\"/></samples></blend_space></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.BlendSpaceSampleOutsideRange" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Move\"><nodes><node id=\"1\" name=\"Move\"><blend_space x=\"Speed\" min_x=\"0\" max_x=\"1\"><samples>"
                                                 "<sample clip=\"Idle\"/><sample clip=\"Walk\" x=\"2\"/></samples></blend_space></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.BlendSpaceCoincidentSamples" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Move\"><nodes><node id=\"1\" name=\"Move\"><blend_space x=\"Speed\" y=\"Direction\" min_x=\"0\" max_x=\"1\" min_y=\"0\" max_y=\"1\"><samples>"
                                                 "<sample clip=\"Idle\"/><sample clip=\"Walk\" x=\"1\"/><sample clip=\"Run\" x=\"1\" y=\"1\"/><sample clip=\"Sprint\" x=\"1\" y=\"1\"/>"
                                                 "</samples></blend_space></node></nodes></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 포즈 노드 종류는 표(`AnimationPoseNodeRegistrySubsystem`)의 이름이다 — 모르는 이름과 종류의 계약(입력 수 · weight)을 어긴 정의는 로드 오류다
 */
SW_TEST_CASE( AnimationGraphAssetTest, PoseNodeTypeComesFromRegistry )
{
    sw::AnimationGraphAsset graph;
    SW_EXPECT_LOG( "AnimationGraphAsset.AnimationGraphNodeUnknown" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"W\"><nodes><node id=\"1\" name=\"W\"><pose_node type=\"Mystery\" weight=\"W\"><inputs><item>A</item><item>B</item></inputs></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.PoseNodeInputs" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"W\"><nodes><node id=\"1\" name=\"W\"><pose_node type=\"BlendPoses\" weight=\"W\"><inputs><item>A</item></inputs></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.BlendPosesNeedsWeight" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"W\"><nodes><node id=\"1\" name=\"W\"><pose_node type=\"BlendPoses\"><inputs><item>A</item><item>B</item></inputs></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_TRUE( graph._listNode.empty() );
}

/**
 * @brief [AnimationGraphAssetTest] Mirror(축) · Montage(섹션 · 다음 · 분기)를 읽고 같은 글로 다시 쓴다
 */
SW_TEST_CASE( AnimationGraphAssetTest, MirrorAndMontageRoundTrip )
{
    constexpr sw::string_view kText = "<AnimationGraphAsset entry=\"WaveMirrored\"><parameters><parameter name=\"Done\" kind=\"Bool\"/></parameters><nodes>"
                                      "<node id=\"1\" name=\"WaveMirrored\"><pose_node type=\"Mirror\" mirror_axis=\"X\"><inputs><item>Wave</item></inputs></pose_node></node>"
                                      "<node id=\"2\" name=\"Reload\"><pose_node type=\"Montage\"><inputs><item>ReloadClip</item></inputs><sections>"
                                      "<section name=\"Start\" start=\"0\" next=\"Loop\"/>"
                                      "<section name=\"Loop\" start=\"0.5\" next=\"Loop\" branch_param=\"Done\" branch=\"End\"/>"
                                      "<section name=\"End\" start=\"1\"/>"
                                      "</sections></pose_node></node>"
                                      "</nodes></AnimationGraphAsset>";
    sw::AnimationGraphAsset   graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kText ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listNode.size() );
    SW_EXPECT_TRUE( graph._listNode[0]._poseNode._mirrorAxis == sw::AnimationMirrorAxis::X );
    const sw::vector<sw::AnimationMontageSection>& listSection = graph._listNode[1]._poseNode._listSection;
    SW_REQUIRE_EQUAL( size_t{ 3 }, listSection.size() );
    SW_EXPECT_EQUAL( 0.5f, listSection[1]._startSeconds );
    SW_EXPECT_TRUE( listSection[1]._next == sw::hashed_string( "Loop" ) );
    SW_EXPECT_TRUE( listSection[1]._branchParameter == sw::hashed_string( "Done" ) );
    SW_EXPECT_TRUE( listSection[1]._branch == sw::hashed_string( "End" ) );
    SW_EXPECT_TRUE( listSection[2]._next.empty() );

    sw::AnimationGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( graph.toXML() ) );
    SW_EXPECT_EQUAL( graph.toXML(), reread.toXML() );
    SW_EXPECT_TRUE( reread._listNode[0]._poseNode._mirrorAxis == sw::AnimationMirrorAxis::X );
    SW_EXPECT_EQUAL( size_t{ 3 }, reread._listNode[1]._poseNode._listSection.size() );
}

/**
 * @brief [AnimationGraphAssetTest] Mirror 는 축이, Montage 는 섹션 · 이어지는 이름 · 차례 · 분기 짝이 계약이다 — 어기면 로드 오류다
 */
SW_TEST_CASE( AnimationGraphAssetTest, MirrorAndMontageContracts )
{
    sw::AnimationGraphAsset graph;
    SW_EXPECT_LOG( "AnimationPoseNode.MirrorNeedsAxis" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"M\"><nodes><node id=\"1\" name=\"M\"><pose_node type=\"Mirror\"><inputs><item>A</item></inputs></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.MontageNeedsSections" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"M\"><nodes><node id=\"1\" name=\"M\"><pose_node type=\"Montage\"><inputs><item>A</item></inputs></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.MontageSectionLink" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"M\"><nodes><node id=\"1\" name=\"M\"><pose_node type=\"Montage\"><inputs><item>A</item></inputs><sections>"
                                                 "<section name=\"S\" start=\"0\" next=\"Nowhere\"/></sections></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.MontageSectionOrder" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"M\"><nodes><node id=\"1\" name=\"M\"><pose_node type=\"Montage\"><inputs><item>A</item></inputs><sections>"
                                                 "<section name=\"S\" start=\"0.5\"/><section name=\"T\" start=\"0.2\"/></sections></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationPoseNode.MontageBranchNeedsBoth" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"M\"><nodes><node id=\"1\" name=\"M\"><pose_node type=\"Montage\"><inputs><item>A</item></inputs><sections>"
                                                 "<section name=\"S\" start=\"0\" branch=\"S\"/></sections></pose_node></node></nodes></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.UnexpectedElement" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"M\"><nodes><node id=\"1\" name=\"M\"><pose_node type=\"Montage\"><inputs><item>A</item></inputs><sections>"
                                                 "<part name=\"S\" start=\"0\"/></sections></pose_node></node></nodes></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 그래프가 이름으로 부르는 파라미터는 `<parameters>` 의 선언과 대조한다 — 없는 이름 · 종류가 틀린 이름 · 겹친 선언 · 켜진 채 시작하는 트리거는 로드 오류다
 */
SW_TEST_CASE( AnimationGraphAssetTest, ParameterUsesMatchTheDeclaration )
{
    sw::AnimationGraphAsset graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kGraph ) );
    SW_REQUIRE_EQUAL( size_t{ 5 }, graph._listParameter.size() );
    SW_EXPECT_TRUE( graph._listParameter[3]._kind == sw::AnimationParameterKind::Trigger );
    SW_EXPECT_EQUAL( 0.5f, graph._listParameter[2]._value );
    SW_EXPECT_TRUE( graph.toXML().find( "<parameter name=\"Hit\" kind=\"Trigger\"" ) != sw::string::npos );

    SW_EXPECT_LOG( "AnimationGraphAsset.ParameterUndeclared" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Idle\"><nodes><node id=\"1\" name=\"Idle\"/><node id=\"2\" name=\"Walk\"/></nodes>"
                                                 "<links><link id=\"1\" from=\"1\" to=\"2\"><condition param=\"Speed\" op=\"Greater\" value=\"0.5\"/></link></links></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.ParameterUndeclared" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset entry=\"Idle\"><parameters><parameter name=\"Hit\" kind=\"Trigger\"/></parameters>"
                                                 "<nodes><node id=\"1\" name=\"Idle\"/><node id=\"2\" name=\"Walk\"/></nodes>"
                                                 "<links><link id=\"1\" from=\"1\" to=\"2\"><condition param=\"Hit\" op=\"Greater\" value=\"0.5\"/></link></links></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.ParameterRepeats" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><parameters><parameter name=\"Speed\" kind=\"Float\"/><parameter name=\"speed\" kind=\"Bool\"/></parameters></AnimationGraphAsset>" ) );
    SW_EXPECT_LOG( "AnimationGraphAsset.ParameterDefault" );
    SW_EXPECT_FALSE( graph.loadFromDetachedText( "<AnimationGraphAsset><parameters><parameter name=\"Hit\" kind=\"Trigger\" value=\"1\"/></parameters></AnimationGraphAsset>" ) );
}

/**
 * @brief [AnimationGraphAssetTest] 그래프가 아직 선언하지 않은 파라미터 묶음(비동기 로드 중)에 이름으로 쓴 값은 오류 없이 보관했다가 선언이 적용하고, 선언에 없는 이름은 그때 오류로 낸다
 * @details 이름 쓰기는 스폰 때 한 번 쓰는 값이다(벤치의 블렌드 파라미터 흩기). 버리면 그래프가 늦게 읽힌 캐릭터는 영영 기본값에 남는다(부하 시나리오 locomotion_2d 가 400 명 모두 표본 하나를 섞었다).
 *          변이: 보관하지 않으면 첫 단언이 0 을 본다. 선언에 없는 보관 값을 조용히 버리면 `declare` 가 true 를 내고 기대한 로그가 없다.
 */
SW_TEST_CASE( AnimationGraphAssetTest, ParameterWritesBeforeTheDeclarationApplyAtTheDeclaration )
{
    sw::AnimationParameterSet parameters;
    SW_EXPECT_TRUE( parameters.setNumberByName( sw::hashed_string( "Gait" ), 1.0f ) );
    SW_EXPECT_TRUE( parameters.setNumberByName( sw::hashed_string( "Gait" ), 2.0f ) ); // 같은 이름은 나중 값

    sw::AnimationParameterEntry gait;
    gait._name = sw::hashed_string( "Gait" );
    SW_REQUIRE_TRUE( parameters.declare( { gait } ) );
    SW_EXPECT_EQUAL( 2.0f, parameters.getValueByName( sw::hashed_string( "Gait" ) ) );

    sw::AnimationParameterSet unknown;
    SW_EXPECT_TRUE( unknown.setNumberByName( sw::hashed_string( "Turn" ), 1.0f ) ); // 선언 전에는 아직 모른다
    SW_EXPECT_LOG( "AnimationParameter.NotNumberName" );
    SW_EXPECT_FALSE( unknown.declare( { gait } ) );
}

/** @brief [AnimationGraphAssetTest] 파일 본 마스크를 읽어도 그래프가 적은 이름이 남는다 — 레이어가 이름으로 찾는다 */
SW_TEST_CASE( AnimationGraphAssetTest, BoneMaskFileKeepsTheNameGivenByTheGraph )
{
    sw::AnimationBoneMaskDef mask{};
    mask._name = sw::hashed_string( "UpperBody" );
    SW_REQUIRE_TRUE( mask.loadFromAsset( sw::AssetID{ "game/animation/shooter_3d/masks/ubc_upper_body.bonemask.xml" } ) );
    SW_EXPECT_TRUE( mask._name == sw::hashed_string( "UpperBody" ) );
}

SW_TEST_FILE_END()
