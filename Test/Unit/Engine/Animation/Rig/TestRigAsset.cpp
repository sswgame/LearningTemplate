// RigAssetTest — 리그 파일(`*.rig.xml`) 읽기: 노드 종류마다의 칸(RigNodeParams.h)과 목록 원소, 모르는 키 · 범위 밖 값 · 모드에 없는 키를 막는지.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigJiggleNode.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Rig/RigAssetTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestRigAsset )

using namespace sw;

/**
 * @brief [RigAssetTest] 노드 종류마다의 칸과 목록 원소를 읽는다 — 공통 키(가중치 · 켜짐), 열거(충돌체 모양 · 관절 제한 종류), 도 단위 회전
 */
SW_TEST_CASE( RigAssetTest, ReadsNodePropertiesAndItems )
{
    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( R"(<RigAsset planar="true">
        <targets>
            <item name="Grip" socket="Grip" skeletalMesh="Weapon" space="hand.r" rotation="0,90,0" />
        </targets>
        <nodes>
            <item type="TwoBoneIK" name="Arm" weight="0.5" enabled="false" root="upperarm.l" mid="lowerarm.l" end="hand.l" target="Grip" match_rotation="true" />
            <item type="CCDChain" name="Tail" target="Grip" iterations="4" max_step_degrees="30">
                <bones><item>tail1</item><item>tail2</item></bones>
                <limits><item bone="tail1" type="Hinge" min_degrees="-10" max_degrees="10" /></limits>
            </item>
            <item type="SpringChain" name="Cape" stiffness="0.2" damping="0.3" gravity="0,-5,0">
                <bones><item>cape1</item><item>cape2</item><item>cape3</item></bones>
                <colliders><item bone="spine" shape="Capsule" a="0,0,0" b="0,0.3,0" radius="0.1" /></colliders>
                <joints><item stiffness="0.5" /><item /></joints>
            </item>
            <item type="Position" name="Follow" bone="weapon" target="Grip" maintain_offset="true" />
        </nodes>
    </RigAsset>)",
                                                 "good.rig.xml" ) );
    SW_EXPECT_TRUE( asset.isPlanar() );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( asset.getTargets().size() ) );
    SW_EXPECT_TRUE( asset.getTargets()[0]._type == RigTargetType::Socket );
    SW_EXPECT_TRUE( asset.getTargets()[0]._space == hashed_string( "hand.r" ) );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( asset.getNodes().size() ) );
    const RigNode& arm = *asset.getNodes()[0];
    SW_EXPECT_NEAR( 0.5f, arm.getWeight(), 1e-6f );
    SW_EXPECT_FALSE( arm.isEnabled() );
    SW_EXPECT_TRUE( asset.getNodes()[3]->isEnabled() ); // 적지 않으면 켜짐
    SW_EXPECT_NEAR( 1.0f, asset.getNodes()[3]->getWeight(), 1e-6f );
}

namespace
{
    /** @brief 노드 한 줄을 리그로 읽습니다(대상 `Grip` 은 늘 있다). */
    bool loadNode( const utf8* pNodeLine )
    {
        RigAsset                                 asset;
        StringBuilder<constant::buffer::kMax256> xml;
        xml.appendFormat( R"(<RigAsset><targets><item name="Grip" bone="hand.r" /></targets><nodes>%#</nodes></RigAsset>)", pNodeLine );
        return asset.loadFromDetachedText( xml.view(), "bad.rig.xml" );
    }
} // namespace

/** @brief [RigAssetTest] 노드 종류의 구조체에 없는 키는 실패다 */
SW_TEST_CASE( RigAssetTest, RejectsUnknownKey )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="TwoBoneIK" name="Arm" root="a" mid="b" end="c" target="Grip" typo="1" />)" ) );
}

/** @brief [RigAssetTest] 노드 종류의 자식 원소 칸이 아닌 자식은 실패다 — 자식 칸이 없는 종류도, 속성으로 적을 물성을 자식으로 적은 것도 조용히 넘기지 않는다 */
SW_TEST_CASE( RigAssetTest, RejectsUnknownChildElement )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="TwoBoneIK" name="Arm" root="a" mid="b" end="c" target="Grip"><typo /></item>)" ) );
    SW_EXPECT_FALSE( loadNode( R"(<item type="SpringChain" name="Cape"><bones><item>a</item><item>b</item></bones><stiffness>0.2</stiffness></item>)" ) );
    SW_EXPECT_TRUE( loadNode( R"(<item type="SpringChain" name="Cape" stiffness="0.2"><bones><item>a</item><item>b</item></bones></item>)" ) );
}

/** @brief [RigAssetTest] 데이터가 종류를 다른 대소문자로 적어도 노드의 종류 이름은 등록 이름이다 — 종류로 노드를 고르는 쪽(지글 그룹 검증 · 몸 흔들림)이 빠뜨리지 않는다 */
SW_TEST_CASE( RigAssetTest, NodeTypeNameIsTheRegisteredName )
{
    const RigNodeEntry* const pEntry = RigNodeRegistry::find( "jiggle" );
    SW_REQUIRE_NOT_NULL( pEntry );
    const unique_ptr<RigNode> node = pEntry->createNode();
    SW_REQUIRE_TRUE( node != nullptr );
    SW_EXPECT_TRUE( node->getTypeName().view() == RigJiggleNode::kTypeName );
    SW_EXPECT_TRUE( node->clone()->getTypeName().view() == RigJiggleNode::kTypeName );
}

/** @brief [RigAssetTest] 공통 키의 범위(가중치 0..1)는 PROPERTY 가 본다 */
SW_TEST_CASE( RigAssetTest, RejectsWeightOutOfRange )
{
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="TwoBoneIK" name="Arm" weight="1.5" root="a" mid="b" end="c" target="Grip" />)" ) );
}

/** @brief [RigAssetTest] 필수 칸이 빠지면 실패다 */
SW_TEST_CASE( RigAssetTest, RejectsMissingRequiredField )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="TwoBoneIK" name="Arm" root="a" mid="b" target="Grip" />)" ) );
}

/** @brief [RigAssetTest] 위치 제약은 변환 복사의 `position` 키를 받지 않는다(모드에 없는 키) */
SW_TEST_CASE( RigAssetTest, RejectsKeyOutsideMode )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="Position" name="Follow" bone="weapon" target="Grip" position="false" />)" ) );
}

/** @brief [RigAssetTest] 회전 제한은 축마다 min 이 max 를 넘지 않아야 한다 — 거꾸로 적은 축은 본을 한 각에 굳힌다 */
SW_TEST_CASE( RigAssetTest, LimitRotationRejectsInvertedAxis )
{
    SW_EXPECT_LOG( "Rig.Rig" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="LimitRotation" name="Neck" bone="a" min_degrees="-10,30,-10" max_degrees="10,-30,10" />)" ) );
    SW_EXPECT_TRUE( loadNode( R"(<item type="LimitRotation" name="Neck" bone="a" min_degrees="-10,-30,-10" max_degrees="10,30,10" />)" ) );
}

/** @brief [RigAssetTest] 열거 칸은 이름으로 읽는다 — 모르는 이름은 실패다 */
SW_TEST_CASE( RigAssetTest, RejectsUnknownEnumName )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_FALSE( loadNode( R"(<item type="SpringChain" name="Cape"><bones><item>a</item><item>b</item></bones>
        <colliders><item bone="spine" shape="Box" radius="0.1" /></colliders></item>)" ) );
}

/**
 * @brief [RigAssetTest] 리타깃 프로필 — 쓴 글을 다시 읽으면 같은 값이다(루트 칸 · 짝 · 사슬 · 리타깃 포즈)
 */
SW_TEST_CASE( RigAssetTest, RetargetProfileRoundTrips )
{
    RetargetProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<RetargetProfile source_skeleton="a.skeleton.xml" translation="Copy" map_same_names="true" height_ratio="1.25">
        <root source="root" target="Root" />
        <pelvis source="hips" target="Hips" />
        <chains><item name="LeftArm" ik_goal="true"><source><item>upperarm.l</item></source><target><item>UpperArm_L</item></target></item></chains>
        <bone_map><item source="head" target="Head" /></bone_map>
        <target_pose><item bone="UpperArm_L" rotation="0,0,-40" /></target_pose>
    </RetargetProfile>)",
                                                   "a.retarget.xml" ) );
    RetargetProfile again;
    SW_REQUIRE_TRUE( again.loadFromDetachedText( profile.toXML(), "again.retarget.xml" ) );
    SW_EXPECT_TRUE( again.getTranslationMode() == RetargetTranslationMode::Copy );
    SW_EXPECT_TRUE( again.shouldMapSameNames() );
    SW_EXPECT_NEAR( 1.25f, again.getHeightRatioOverride(), 1e-6f );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( again.getChains().size() ) );
    SW_EXPECT_TRUE( again.getChains()[0]._bIKGoal );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( again.getBonePairs().size() ) );
    SW_EXPECT_TRUE( again.getBonePairs()[0]._target == hashed_string( "Head" ) );
    SW_EXPECT_TRUE( again.toXML() == profile.toXML() );
}

/** @brief [RigAssetTest] 리타깃 높이 비는 적으면 양수여야 한다(적지 않은 0 은 "계산한다" 뜻이라 검사하지 않는다) */
SW_TEST_CASE( RigAssetTest, RetargetRejectsNonPositiveHeightRatio )
{
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    RetargetProfile profile;
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<RetargetProfile height_ratio="0"><root source="a" target="b" /><pelvis source="c" target="d" /><chains /></RetargetProfile>)", "bad.retarget.xml" ) );
}

/**
 * @brief [RigAssetTest] 실패한 다시 읽기 뒤 리타깃 프로필은 부르기 전 값 그대로다(에디터 되돌리기 · 다시 읽기가 쓰던 프로필을 잃지 않는다)
 * @details 변이: `loadComposed` 의 `StagedRead::into` 를 빼고 대상에 읽으면 먼저 비우므로 사슬 · 루트가 사라져 단언이 진다.
 */
SW_TEST_CASE( RigAssetTest, FailedRetargetRereadKeepsTheProfile )
{
    RetargetProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<RetargetProfile translation="Copy">
        <root source="root" target="Root" />
        <pelvis source="hips" target="Hips" />
        <chains><item name="LeftArm"><source><item>upperarm.l</item></source><target><item>UpperArm_L</item></target></item></chains>
    </RetargetProfile>)",
                                                   "good.retarget.xml" ) );
    const string before = profile.toXML();

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<RetargetProfile height_ratio="0"><root source="a" target="b" /><pelvis source="c" target="d" /><chains /></RetargetProfile>)", "bad.retarget.xml" ) );
    SW_EXPECT_TRUE( profile.getSourceRoot() == hashed_string( "root" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( profile.getChains().size() ) );
    SW_EXPECT_TRUE( profile.toXML() == before );
}

/**
 * @brief [RigAssetTest] 차이 파일 — 노드는 이름으로 합치고(적지 않은 칸은 물려받음), `_before` 로 끼우고 `_op="Remove"` 로 뺀다. 평가 순서가 그대로 따라온다
 */
SW_TEST_CASE( RigAssetTest, ChildMergesNodesByName )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.rig.xml" ), R"(<RigAsset><targets><item name="Grip" bone="hand.r" /></targets><nodes>
        <item type="TwoBoneIK" name="Arm" weight="0.5" root="upperarm.l" mid="lowerarm.l" end="hand.l" target="Grip" />
        <item type="Position" name="Follow" bone="weapon" target="Grip" />
        <item type="Position" name="Extra" bone="extra" target="Grip" />
    </nodes></RigAsset>)" )
                         .has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "base.rig.xml" ).str();
    RigAsset                                 asset;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<RigAsset _base=\"%#\"><nodes><item name=\"Arm\" weight=\"0.25\" /><item name=\"Extra\" _op=\"Remove\" /><item type=\"Position\" name=\"First\" bone=\"first\" target=\"Grip\" _before=\"Arm\" /></nodes></RigAsset>", baseID );
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( xml.view(), "child.rig.xml" ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_TRUE( asset.getNodes()[0]->getName() == hashed_string( "First" ) );
    SW_EXPECT_TRUE( asset.getNodes()[1]->getName() == hashed_string( "Arm" ) );
    SW_EXPECT_NEAR( 0.25f, asset.getNodes()[1]->getWeight(), 1e-6f );
    SW_EXPECT_TRUE( asset.getNodes()[2]->getName() == hashed_string( "Follow" ) );
    SW_EXPECT_TRUE( RigAssetTestAccess::findTargetIndex( asset, hashed_string( "Grip" ) ) == 0u ); // 물려받음
}

/**
 * @brief [RigAssetTest] 리타겟 차이 파일 — 사슬은 이름, 뼈 짝은 원본 뼈, 자세는 뼈로 합치고 `root` 처럼 하나뿐인 칸은 적은 속성만 덮는다
 */
SW_TEST_CASE( RigAssetTest, RetargetChildMergesByKeys )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.retarget.xml" ), R"(<RetargetProfile>
        <root source="root" target="root" /><pelvis source="pelvis" target="hips" />
        <chains>
            <item name="LeftArm"><source><item>a</item></source><target><item>b</item></target></item>
            <item name="RightArm"><source><item>c</item></source><target><item>d</item></target></item>
        </chains>
        <bone_map><item source="head" target="head" /></bone_map>
    </RetargetProfile>)" )
                         .has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "base.retarget.xml" ).str();
    RetargetProfile                          profile;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<RetargetProfile _base=\"%#\"><pelvis target=\"pelvis_b\" /><chains><item name=\"RightArm\"><target><item>e</item></target></item></chains><bone_map><item source=\"head\" target=\"head_b\" /></bone_map></RetargetProfile>", baseID );
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml.view(), "child.retarget.xml" ) );
    const string written = profile.toXML();
    SW_EXPECT_TRUE( written.find( "pelvis_b" ) != string::npos );
    SW_EXPECT_TRUE( written.find( "source=\"pelvis\"" ) != string::npos ); // 물려받음
    SW_EXPECT_TRUE( written.find( "head_b" ) != string::npos );
    SW_EXPECT_TRUE( written.find( "LeftArm" ) != string::npos );
    SW_EXPECT_TRUE( written.find( "<item>e</item>" ) != string::npos );
    SW_EXPECT_TRUE( written.find( "<item>d</item>" ) == string::npos ); // 뼈 목록은 통째로 바뀐다
}

/**
 * @brief [RigAssetTest] 리타겟 변형 저장 — 부모(`_base`)를 가리키던 프로필은 부모와의 차이로 쓰고(물려받은 사슬 · 짝은 적지 않는다), 저장 → 다시 읽기가 같은 프로필이다
 */
SW_TEST_CASE( RigAssetTest, RetargetChildSavesOnlyItsDifference )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.retarget.xml" ), R"(<RetargetProfile>
        <root source="root" target="root" /><pelvis source="pelvis" target="hips" />
        <chains>
            <item name="LeftArm"><source><item>a</item></source><target><item>b</item></target></item>
            <item name="RightArm"><source><item>c</item></source><target><item>d</item></target></item>
        </chains>
    </RetargetProfile>)" )
                         .has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "base.retarget.xml" ).str();
    RetargetProfile                          profile;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<RetargetProfile _base=\"%#\"><pelvis target=\"pelvis_b\" /></RetargetProfile>", baseID );
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml.view(), "child.retarget.xml" ) );
    SW_EXPECT_EQUAL( baseID, profile.getBaseID() );
    vector<RetargetBonePair> listPair = profile.getBonePairs();
    listPair.push_back( RetargetBonePair{ hashed_string( "head" ), hashed_string( "head_b" ) } );
    profile.setBonePairs( std::move( listPair ) );

    const optional<AbsolutePath> childPath = AbsolutePath::tryMake( domain.makeDiskPath( "child.retarget.xml" ).str() );
    SW_REQUIRE_TRUE( childPath.has_value() );
    SW_REQUIRE_TRUE( profile.saveToFile( *childPath ) );
    string saved;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( *childPath, saved ).has_value() );
    SW_EXPECT_TRUE( saved.find( baseID ) != string::npos );
    SW_EXPECT_TRUE( saved.find( "head_b" ) != string::npos );
    SW_EXPECT_TRUE( saved.find( "LeftArm" ) == string::npos ); // 물려받은 사슬은 적지 않는다

    const shared_ptr<const RetargetProfile> pReloaded = SharedAssetCache<RetargetProfile>::load( test::ScopedScratchDomain::makeID( "child.retarget.xml" ).view() ).snapshot();
    SW_REQUIRE_TRUE( pReloaded != nullptr );
    SW_EXPECT_EQUAL( profile.toXML(), pReloaded->toXML() );
    SW_EXPECT_EQUAL( baseID, pReloaded->getBaseID() );
}

/** @brief [RigAssetTest] 이름이 겹친 종류(대소문자만 달라도)는 거절되고 먼저 오른 엔진 종류가 남는다. 그 거절은 다음 종류의 등록을 막지 않는다 */
SW_TEST_CASE( RigAssetTest, RejectedNodeTypeDoesNotDropLaterTypes )
{
    const RigNodeFactory createNothing = []() -> unique_ptr<RigNode> { return nullptr; };
    const RigNodeEntry   duplicate{ "twoboneik", createNothing };
    const RigNodeEntry   later{ "TestLaterType", createNothing };
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const Subscription duplicateSubscription = RigNodeRegistry::subscribeEntry( &duplicate );
    const Subscription laterSubscription     = RigNodeRegistry::subscribeEntry( &later );
    const RigNodeEntry* const pTwoBone       = RigNodeRegistry::find( "TwoBoneIK" );
    SW_REQUIRE_NOT_NULL( pTwoBone );
    SW_EXPECT_TRUE( pTwoBone != &duplicate );
    SW_EXPECT_TRUE( RigNodeRegistry::find( "TestLaterType" ) == &later );
}

SW_TEST_FILE_END()
