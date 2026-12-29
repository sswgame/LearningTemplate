// RigFileRewriteTest — 리그 파일 되쓰기: 변형(`_base`) 파일은 물려받은 노드 · 대상을 이름 열쇠의 덮어쓰기 줄로 더하고 부모를 지킨다. 노드 저작(더하기 · 빼기 · 칸 고치기)과 종류마다의 새 노드 틀(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/Asset/RigSaveParams.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigJiggleNode.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/Play/EditorPlaySessionSubsystemTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Engine/Animation/Rig/RigAssetTestAccess.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRigSaveParams )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct RigSaveParamsTestAccess @brief `RigSaveParams` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RigSaveParamsTestAccess
    {
        static constexpr const utf8* kRewriteRigXML         = "rewriteRigXML";
        static constexpr const utf8* kCollectNodeAttributes = "collectNodeAttributes";
        static constexpr const utf8* kCanBindNodes          = "canBindNodes";

        static bool rewriteRigXML( string_view xmlText, string_view sourceLabel, const RigSaveParams& params, string& outXMLText ) { return test::ReflectedMethod<bool( string_view, string_view, const RigSaveParams&, string& )>::callStatic<RigSaveParams>( kRewriteRigXML, xmlText, sourceLabel, params, outXMLText ); }
        static void collectNodeAttributes( const RigNodeRegistrySubsystem& registry, string_view xmlText, string_view sourceLabel, const hashed_string& nodeName, vector<RigSaveParams::NodeAttribute>& outListAttribute ) { test::ReflectedMethod<void( const RigNodeRegistrySubsystem&, string_view, string_view, const hashed_string&, vector<RigSaveParams::NodeAttribute>& )>::callStatic<RigSaveParams>( kCollectNodeAttributes, registry, xmlText, sourceLabel, nodeName, outListAttribute ); }
        static bool canBindNodes( string_view xmlText, string_view sourceLabel, const Skeleton& skeleton ) { return test::ReflectedMethod<bool( string_view, string_view, const Skeleton& )>::callStatic<RigSaveParams>( kCanBindNodes, xmlText, sourceLabel, skeleton ); }
    };

    /// @brief 노드 저작 테스트의 바탕 리그입니다 — 대상 `Grip`(사슬 스켈레톤의 뿌리 본)과 노드 둘(스케일 · 위치 제약). 본은 `test::PlayableTestUtil::makeChainSkeleton( 5 )` 의 것이다.
    constexpr const utf8* kAuthoringRigText = R"(<RigAsset><targets><item name="Grip" bone="bone0" /></targets><nodes>
        <item type="ScaleBone" name="Shrink" bone="bone4" scale="0.5,0.5,0.5" weight="0.5" />
        <item type="Position" name="Follow" bone="bone3" target="Grip" maintain_offset="true" />
    </nodes></RigAsset>)";

    /** @brief 엔진 노드 종류가 등록된 표입니다. */
    const RigNodeRegistrySubsystem& getRigNodeRegistry()
    {
        return engine::EngineScopeUtil::getSubsystem<RigNodeRegistrySubsystem>();
    }

    /** @brief 새 노드 틀의 값입니다 — 사슬 스켈레톤의 끝 본(`bone4`)을 고르고 조상을 차례로, 대상은 `Grip`. */
    RigSaveParams::NodeTemplateParams makeTemplateParams( const hashed_string& type, const utf8* pName )
    {
        RigSaveParams::NodeTemplateParams params;
        params._type     = type;
        params._name     = hashed_string( pName );
        params._target   = hashed_string( "Grip" );
        params._listBone = { hashed_string( "bone4" ), hashed_string( "bone3" ), hashed_string( "bone2" ), hashed_string( "bone1" ), hashed_string( "bone0" ) };
        return params;
    }

    /** @brief @p text 에 @p part 가 나오는 횟수입니다. */
    uint32 countText( string_view text, string_view part )
    {
        uint32 count = 0;
        for ( size_t at = text.find( part ); at != string_view::npos; at = text.find( part, at + part.size() ) )
        {
            ++count;
        }
        return count;
    }
} // namespace

/**
 * @brief [RigFileRewriteTest] 변형 저장 — 물려받은 노드를 고치면 그 이름의 덮어쓰기 줄이 생기고(모든 칸), 물려받은 다른 칸은 적지 않으며 `_base` 가 남는다. 다시 읽으면 고친 값이다
 */
SW_TEST_CASE( RigFileRewriteTest, VariantWritesOverrideRows )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.rig.xml" ), R"(<RigAsset><targets><item name="Grip" bone="hand.r" /></targets><nodes>
        <item type="TwoBoneIK" name="Arm" weight="0.5" root="upperarm.l" mid="lowerarm.l" end="hand.l" target="Grip" />
        <item type="Position" name="Follow" bone="weapon" target="Grip" />
    </nodes></RigAsset>)" )
                         .has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "base.rig.xml" ).str();
    StringBuilder<constant::buffer::kMax256> childTextBuilder;
    childTextBuilder.appendFormat( "<RigAsset _base=\"%#\"><nodes><item name=\"Arm\" weight=\"0.25\" /></nodes></RigAsset>", baseID );
    const string childText( childTextBuilder.view() );

    RigSaveParams params;
    params._listNode.push_back( RigSaveParams::NodeSaveParams{ hashed_string( "Follow" ), 0.75f, false } );
    RigSaveParams::TargetSaveParams grip;
    grip._name        = hashed_string( "Grip" );
    grip._translation = float3{ 0.0f, 1.0f, 0.0f };
    grip._rotation    = quaternion::Identity;
    params._listTarget.push_back( grip );
    string written;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( childText, "child.rig.xml", params, written ) );
    SW_EXPECT_TRUE( written.find( baseID ) != string::npos );
    SW_EXPECT_TRUE( written.find( "Follow" ) != string::npos );
    SW_EXPECT_TRUE( written.find( "weapon" ) == string::npos ); // 물려받은 칸은 적지 않는다
    SW_EXPECT_TRUE( written.find( "hand.r" ) == string::npos );

    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( written, "child.rig.xml" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_NEAR( 0.25f, asset.getNodes()[0]->getWeight(), 1e-6f );
    SW_EXPECT_NEAR( 0.75f, asset.getNodes()[1]->getWeight(), 1e-6f );
    SW_EXPECT_TRUE( RigAssetTestAccess::findTargetIndex( asset, hashed_string( "Grip" ) ) == 0u );
}

/**
 * @brief [RigFileRewriteTest] 노드 저작 — 한 번의 되쓰기가 노드를 빼고, 남은 노드의 대상 본을 고치고, 틀로 지은 새 노드를 끝에 더한다. 다시 읽은 리그가 그 값이고 스켈레톤에 묶인다
 */
SW_TEST_CASE( RigFileRewriteTest, AddsRemovesAndEditsNodes )
{
    const expected<string> added = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( "TwoBoneIK" ), "Arm" ) );
    SW_REQUIRE_TRUE( added.has_value() );

    RigSaveParams params;
    params._listRemovedNode.push_back( hashed_string( "Follow" ) );
    params._listNodeAttribute.push_back( RigSaveParams::NodeAttributeSaveParams{ hashed_string( "Shrink" ), "bone", "bone2" } );
    params._listAddedNode.push_back( *added );
    string written;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( kAuthoringRigText, "authoring.rig.xml", params, written ) );

    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( written, "authoring.rig.xml" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_TRUE( asset.getNodes()[0]->getName() == hashed_string( "Shrink" ) );
    SW_EXPECT_NEAR( 0.5f, asset.getNodes()[0]->getWeight(), 1e-6f ); // 건드리지 않은 칸은 그대로다
    SW_EXPECT_TRUE( asset.getNodes()[1]->getName() == hashed_string( "Arm" ) );
    SW_EXPECT_TRUE( asset.getNodes()[1]->getTypeName() == hashed_string( "TwoBoneIK" ) );

    // 고친 칸이 파일에 그 값으로 남고, 본 칸은 고르기 칸으로 읽힌다.
    vector<RigSaveParams::NodeAttribute> listAttribute;
    RigSaveParamsTestAccess::collectNodeAttributes( getRigNodeRegistry(), written, "authoring.rig.xml", hashed_string( "Shrink" ), listAttribute );
    const RigSaveParams::NodeAttribute* const pBone = VectorUtil::findBy<&RigSaveParams::NodeAttribute::_key>( listAttribute, string( "bone" ) );
    SW_REQUIRE_NOT_NULL( pBone );
    SW_EXPECT_EQUAL( string( "bone2" ), pBone->_value );
    SW_EXPECT_TRUE( pBone->_type == RigNodeAttributeType::Bone );

    const Skeleton skeleton = test::PlayableTestUtil::makeChainSkeleton( 5u );
    SW_EXPECT_TRUE( RigSaveParamsTestAccess::canBindNodes( written, "authoring.rig.xml", skeleton ) );
}

/** @brief [RigFileRewriteTest] 같은 저작을 한 번 더 되써도(빼기 · 더하기 없이 가중치만) 글이 바뀌지 않는다 — 저장 왕복이 더한 노드의 칸 · 자식 목록을 잃지 않는다 */
SW_TEST_CASE( RigFileRewriteTest, AddedNodeSurvivesTheNextRewrite )
{
    const expected<string> added = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( "FABRIKChain" ), "Tail" ) );
    SW_REQUIRE_TRUE( added.has_value() );
    RigSaveParams addParams;
    addParams._listAddedNode.push_back( *added );
    string withNode;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( kAuthoringRigText, "authoring.rig.xml", addParams, withNode ) );

    // "Save to rig" 가 쓰는 값(모든 노드의 지금 가중치 · 켜짐)으로 두 번 되쓴다 — 둘째가 첫째와 같은 바이트다.
    RigSaveParams saveParams;
    saveParams._listNode.push_back( RigSaveParams::NodeSaveParams{ hashed_string( "Shrink" ), 0.5f, true } );
    saveParams._listNode.push_back( RigSaveParams::NodeSaveParams{ hashed_string( "Follow" ), 1.0f, true } );
    saveParams._listNode.push_back( RigSaveParams::NodeSaveParams{ hashed_string( "Tail" ), 1.0f, true } );
    string firstSave;
    string secondSave;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( withNode, "authoring.rig.xml", saveParams, firstSave ) );
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( firstSave, "authoring.rig.xml", saveParams, secondSave ) );
    SW_EXPECT_EQUAL( firstSave, secondSave );

    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( secondSave, "authoring.rig.xml" ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_TRUE( asset.getNodes()[2]->getTypeName() == hashed_string( "FABRIKChain" ) );
}

/**
 * @brief [RigFileRewriteTest] 등록된 노드 종류마다 새 노드 틀이 리그 규칙을 지키고 스켈레톤에 묶인다 — 틀이 엔진의 필수 칸(`RigNodeParams.h` · 노드의 `parse`)과 어긋나면 여기서 진다
 * @details 틀이 없어도 되는 종류는 `Jiggle` 하나다(묶음 이름이 몸 프로필의 것이라 리그 창이 고를 수 없다).
 */
SW_TEST_CASE( RigFileRewriteTest, EveryNodeTypeTemplateLoads )
{
    const Skeleton skeleton = test::PlayableTestUtil::makeChainSkeleton( 5u );
    for ( const hashed_string& typeName : getRigNodeRegistry().getTypeNames() )
    {
        if ( RigSaveParams::hasNodeTemplate( getRigNodeRegistry(), typeName ) == false )
        {
            SW_EXPECT_TRUE( typeName.view() == RigJiggleNode::kTypeName );
            continue;
        }
        const expected<string> added = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( typeName, "Added" ) );
        SW_REQUIRE_TRUE( added.has_value() );
        RigSaveParams params;
        params._listAddedNode.push_back( *added );
        string written;
        SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( kAuthoringRigText, typeName.view(), params, written ) );
        SW_EXPECT_TRUE( RigSaveParamsTestAccess::canBindNodes( written, typeName.view(), skeleton ) );
    }
}

/** @brief [RigFileRewriteTest] 게임 · 키트가 틀과 함께 등록한 종류는 에디터 코드를 고치지 않고 더할 수 있고, 틀 없이 등록한 종류는 더할 수 없다 */
SW_TEST_CASE( RigFileRewriteTest, RegisteredTypeBringsItsTemplate )
{
    const RigNodeFactory createNothing = []() -> unique_ptr<RigNode>
    { return nullptr; };
    const RigNodeRegistrySubsystem::Type arrType[] = {
        { "TestTemplated", createNothing, R"(<item bone="{bone1}" />)" },
        { "TestPlain", createNothing }
    };
    RigNodeRegistrySubsystem registry;
    SW_REQUIRE_TRUE( registry.registerNodes( arrType ) );
    SW_EXPECT_FALSE( RigSaveParams::hasNodeTemplate( registry, hashed_string( "TestPlain" ) ) );
    SW_EXPECT_FALSE( RigSaveParams::hasNodeTemplate( registry, hashed_string( "TestUnknown" ) ) );
    const expected<string> added = RigSaveParams::makeNodeXML( registry, makeTemplateParams( hashed_string( "TestTemplated" ), "Added" ) );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_EQUAL( 1u, countText( *added, "bone=\"bone3\"" ) );
}

/** @brief [RigFileRewriteTest] 틀이 요구하는 조상 · 대상이 없으면 노드를 짓지 않는다 — 빈 이름이 든 노드가 파일에 가지 않는다 */
SW_TEST_CASE( RigFileRewriteTest, TemplateRefusesMissingBoneChainAndTarget )
{
    RigSaveParams::NodeTemplateParams shortChain = makeTemplateParams( hashed_string( "TwoBoneIK" ), "Arm" );
    shortChain._listBone.resize( 2 ); // 2 본 IK 는 끝 · 가운데 · 뿌리 셋이 필요하다
    const expected<string> noChain = RigSaveParams::makeNodeXML( getRigNodeRegistry(), shortChain );
    SW_REQUIRE_FALSE( noChain.has_value() );
    SW_EXPECT_TRUE( noChain.error().type() == Error::Type::InvalidArgument );

    RigSaveParams::NodeTemplateParams noTargetParams = makeTemplateParams( hashed_string( "Position" ), "Follow2" );
    noTargetParams._target                           = hashed_string{};
    const expected<string> noTarget                  = RigSaveParams::makeNodeXML( getRigNodeRegistry(), noTargetParams );
    SW_REQUIRE_FALSE( noTarget.has_value() );
    SW_EXPECT_TRUE( noTarget.error().type() == Error::Type::InvalidArgument );

    const expected<string> noTemplate = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( RigJiggleNode::kTypeName ), "Jiggle" ) );
    SW_REQUIRE_FALSE( noTemplate.has_value() );
    SW_EXPECT_TRUE( noTemplate.error().type() == Error::Type::NotFound );
}

/** @brief [RigFileRewriteTest] 스켈레톤에 없는 본으로 고친 리그는 묶이지 않는다고 답한다 — 쓰기 전에 걸러 리그 전체가 서지 않게 한다 */
SW_TEST_CASE( RigFileRewriteTest, UnknownBoneDoesNotBind )
{
    RigSaveParams params;
    params._listNodeAttribute.push_back( RigSaveParams::NodeAttributeSaveParams{ hashed_string( "Shrink" ), "bone", "no_such_bone" } );
    string written;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( kAuthoringRigText, "authoring.rig.xml", params, written ) ); // 글의 규칙은 지킨다(본 이름은 스켈레톤이 정한다)
    const Skeleton skeleton = test::PlayableTestUtil::makeChainSkeleton( 5u );
    SW_EXPECT_LOG( "Rig.RigUnknownBone" );
    SW_EXPECT_LOG( "RigInstance.RigNodeCouldNot" );
    SW_EXPECT_FALSE( RigSaveParamsTestAccess::canBindNodes( written, "authoring.rig.xml", skeleton ) );
}

/** @brief [RigFileRewriteTest] 파일에 없는 노드를 빼려 하면 쓰지 않는다(변형이 아닌 파일) */
SW_TEST_CASE( RigFileRewriteTest, RemovingAMissingNodeIsRefused )
{
    RigSaveParams params;
    params._listRemovedNode.push_back( hashed_string( "Nobody" ) );
    string written;
    SW_EXPECT_LOG( "RigFileRewrite.RemovedNodeNotInFile" );
    SW_EXPECT_FALSE( RigSaveParamsTestAccess::rewriteRigXML( kAuthoringRigText, "authoring.rig.xml", params, written ) );
    SW_EXPECT_TRUE( written.empty() );
}

/** @brief [RigFileRewriteTest] 변형 저작 — 물려받은 노드를 빼면 `_op="Remove"` 줄이 남고 부모(`_base`)가 지켜진다. 변형에 더한 노드는 물려받은 노드 뒤에 온다 */
SW_TEST_CASE( RigFileRewriteTest, VariantRemovesInheritedNodeAndAppends )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "authoring_base.rig.xml" ), kAuthoringRigText ).has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "authoring_base.rig.xml" ).str();
    StringBuilder<constant::buffer::kMax256> childTextBuilder;
    childTextBuilder.appendFormat( "<RigAsset _base=\"%#\"><nodes><item name=\"Shrink\" weight=\"0.25\" /></nodes></RigAsset>", baseID );
    const string childText( childTextBuilder.view() );

    const expected<string> added = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( "Rotation" ), "Turn" ) );
    SW_REQUIRE_TRUE( added.has_value() );
    RigSaveParams params;
    params._listRemovedNode.push_back( hashed_string( "Follow" ) );
    params._listAddedNode.push_back( *added );
    string written;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( childText, "authoring_child.rig.xml", params, written ) );
    SW_EXPECT_TRUE( written.find( baseID ) != string::npos );
    SW_EXPECT_TRUE( written.find( "_op=\"Remove\"" ) != string::npos );

    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( written, "authoring_child.rig.xml" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_TRUE( asset.getNodes()[0]->getName() == hashed_string( "Shrink" ) );
    SW_EXPECT_NEAR( 0.25f, asset.getNodes()[0]->getWeight(), 1e-6f );
    SW_EXPECT_TRUE( asset.getNodes()[1]->getName() == hashed_string( "Turn" ) );
}

/**
 * @brief [RigFileRewriteTest] 변형 저작 — 물려받은 노드를 뺀 뒤 같은 이름을 다시 더해도 그 노드의 칸을 읽고 고치고 뺄 수 있다
 * @details 결함: `_op="Remove"` 줄과 다시 더한 줄이 이름이 같은데 첫 줄만 봐서, 칸이 비어 보이고 빼기는 Remove 줄만 지워 열쇠가 겹쳤다.
 */
SW_TEST_CASE( RigFileRewriteTest, VariantReaddedNodeCanBeEditedAndRemoved )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "readd_base.rig.xml" ), kAuthoringRigText ).has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "readd_base.rig.xml" ).str();
    StringBuilder<constant::buffer::kMax256> childTextBuilder;
    childTextBuilder.appendFormat( "<RigAsset _base=\"%#\"><nodes /></RigAsset>", baseID );
    const string        childText( childTextBuilder.view() );
    const hashed_string shrink( "Shrink" );

    RigSaveParams removeParams;
    removeParams._listRemovedNode.push_back( shrink );
    string removed;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( childText, "readd_child.rig.xml", removeParams, removed ) );
    SW_EXPECT_EQUAL( 1u, countText( removed, "_op=\"Remove\"" ) );

    const expected<string> added = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( "Rotation" ), "Shrink" ) );
    SW_REQUIRE_TRUE( added.has_value() );
    RigSaveParams addParams;
    addParams._listAddedNode.push_back( *added );
    string restored;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( removed, "readd_child.rig.xml", addParams, restored ) );

    // 빼기와 같은 이름 더하기를 한 번에 해도 같은 글이다 — Remove 줄이 더한 줄보다 앞에 온다.
    RigSaveParams replaceParams;
    replaceParams._listRemovedNode.push_back( shrink );
    replaceParams._listAddedNode.push_back( *added );
    string replaced;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( childText, "readd_child.rig.xml", replaceParams, replaced ) );
    SW_EXPECT_EQUAL( restored, replaced );

    vector<RigSaveParams::NodeAttribute> listAttribute;
    RigSaveParamsTestAccess::collectNodeAttributes( getRigNodeRegistry(), restored, "readd_child.rig.xml", shrink, listAttribute );
    const RigSaveParams::NodeAttribute* const pBone = VectorUtil::findBy<&RigSaveParams::NodeAttribute::_key>( listAttribute, string( "bone" ) );
    SW_REQUIRE_NOT_NULL( pBone );
    SW_EXPECT_EQUAL( string( "bone4" ), pBone->_value );
    SW_EXPECT_TRUE( pBone->_type == RigNodeAttributeType::Bone );

    RigSaveParams editParams;
    editParams._listNodeAttribute.push_back( RigSaveParams::NodeAttributeSaveParams{ shrink, "bone", "bone2" } );
    string edited;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( restored, "readd_child.rig.xml", editParams, edited ) );
    SW_EXPECT_EQUAL( 1u, countText( edited, "bone=\"bone2\"" ) ); // Remove 줄에는 칸을 적지 않는다

    string removedAgain;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( edited, "readd_child.rig.xml", removeParams, removedAgain ) );
    SW_EXPECT_EQUAL( 1u, countText( removedAgain, "_op=\"Remove\"" ) );
    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( removedAgain, "readd_child.rig.xml" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_TRUE( asset.getNodes()[0]->getName() == hashed_string( "Follow" ) );
}

/** @brief [RigFileRewriteTest] 노드를 고치고 더하고 빼도 파일의 주석이 남는다 — 루트 앞 · 대상 목록 · 노드 앞 · 노드 안 */
SW_TEST_CASE( RigFileRewriteTest, NodeEditsKeepComments )
{
    constexpr const utf8*  kRigTextWithComments = R"(<!-- before root --><RigAsset><targets><!-- in targets --><item name="Grip" bone="bone0" /></targets><nodes>
        <!-- before node -->
        <item type="SpringChain" name="Tail"><!-- in node --><bones><item>bone3</item><item>bone4</item></bones></item>
        <item type="ScaleBone" name="Shrink" bone="bone4" scale="0.5,0.5,0.5" />
    </nodes></RigAsset>)";
    const expected<string> added                = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( "Rotation" ), "Turn" ) );
    SW_REQUIRE_TRUE( added.has_value() );
    RigSaveParams params;
    params._listRemovedNode.push_back( hashed_string( "Shrink" ) );
    params._listNodeAttribute.push_back( RigSaveParams::NodeAttributeSaveParams{ hashed_string( "Tail" ), "damping", "0.3" } );
    params._listAddedNode.push_back( *added );
    params._listNode.push_back( RigSaveParams::NodeSaveParams{ hashed_string( "Tail" ), 0.5f, true } );
    RigSaveParams::TargetSaveParams grip;
    grip._name        = hashed_string( "Grip" );
    grip._translation = float3{ 0.0f, 1.0f, 0.0f };
    grip._rotation    = quaternion::Identity;
    params._listTarget.push_back( grip );
    string written;
    SW_REQUIRE_TRUE( RigSaveParamsTestAccess::rewriteRigXML( kRigTextWithComments, "commented.rig.xml", params, written ) );
    for ( const utf8* pComment : { "<!-- before root -->", "<!-- in targets -->", "<!-- before node -->", "<!-- in node -->" } )
    {
        SW_EXPECT_EQUAL( 1u, countText( written, pComment ) );
    }

    RigAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( written, "commented.rig.xml" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( asset.getNodes().size() ) );
    SW_EXPECT_NEAR( 0.5f, asset.getNodes()[0]->getWeight(), 1e-6f );
    SW_EXPECT_TRUE( asset.getNodes()[1]->getName() == hashed_string( "Turn" ) );
}

/** @brief [RigFileRewriteTest] 플레이 중에는 노드를 더하고 빼고 고치는 되쓰기를 거절하고 파일을 건드리지 않는다 — 다시 읽은 리그가 인스턴스를 새로 묶어 저장하지 않은 가중치가 사라진다 */
SW_TEST_CASE( RigFileRewriteTest, NodeAuthoringIsRefusedDuringPlay )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              rigFile = domain.makeDiskPath( "playing.rig.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( rigFile, kAuthoringRigText ).has_value() );

    SubsystemCollection        scope;
    SceneSubsystem             sceneManager;
    EditorPlaySessionSubsystem session;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &session ) );
    const ScopedEditorScope  scopedEditor( scope );
    GameObjectManager* const pObjects = Scene::findObjectManager( sceneManager.createEmptyActiveScene( "Play" ) );
    SW_REQUIRE_NOT_NULL( pObjects );
    GameObject* const pUnit = pObjects->createGameObject( hashed_string( "Unit" ) );
    SW_REQUIRE_NOT_NULL( pUnit );
    PoseModifierComponent* const pModifier = pUnit->addComponent<PoseModifierComponent>();
    SW_REQUIRE_NOT_NULL( pModifier );
    pModifier->setRigPath( test::ScopedScratchDomain::makeID( "playing.rig.xml" ).str() );

    // 모듈 리로드 너머로 플레이를 이어받는 길로 세션을 "플레이 중" 으로 만든다(쓰기 열쇠 없이 되는 공개 길).
    PlaySessionData playing;
    playing._state = PlaySessionState::Playing;
    sceneManager.stashPlaySnapshot( EditorPlaySessionSubsystemTestAccess::saveSessionState( playing ) );
    SW_REQUIRE_TRUE( session.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_FALSE( EditorPlaySessionSubsystem::allowsSceneEdits() );

    SW_EXPECT_LOG( "Editor.SceneEditRefused" );
    const expected<string> added = RigSaveParams::makeNodeXML( getRigNodeRegistry(), makeTemplateParams( hashed_string( "Rotation" ), "Turn" ) );
    SW_REQUIRE_TRUE( added.has_value() );
    RigSaveParams addParams;
    addParams._listAddedNode.push_back( *added );
    RigSaveParams removeParams;
    removeParams._listRemovedNode.push_back( hashed_string( "Follow" ) );
    RigSaveParams editParams;
    editParams._listNodeAttribute.push_back( RigSaveParams::NodeAttributeSaveParams{ hashed_string( "Shrink" ), "bone", "bone2" } );
    for ( const RigSaveParams* pParams : { &addParams, &removeParams, &editParams } )
    {
        SW_EXPECT_TRUE( RigSaveParams::writeToRigFile( *pModifier, *pParams, "Test Rig Edit" ) != RigSaveParams::kSavedStatus );
        string text;
        SW_REQUIRE_TRUE( FileUtil::readTextFile( rigFile, text ).has_value() );
        SW_EXPECT_EQUAL( string( kAuthoringRigText ), text );
    }
}

/** @brief [RigFileRewriteTest] 플레이 중 대상 기즈모와 "Save to rig" 가 쓴 리그 파일을 Stop 뒤에 차례로 되돌린다 — 기록이 Stop 에 버려지면 파일은 바뀐 채 물릴 수 없다 */
SW_TEST_CASE( RigFileRewriteTest, FileEditsDuringPlayAreUndoneAfterStop )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              rigFile = domain.makeDiskPath( "gizmo.rig.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( rigFile, kAuthoringRigText ).has_value() );

    CommandStack stack{
        UndoBufferLimit{ 128u, 1ull << 20 }
    };
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    const ScopedEditorScope  scopedEditor( scope );
    GameObjectManager* const pObjects = Scene::findObjectManager( sceneManager.createEmptyActiveScene( "Play" ) );
    SW_REQUIRE_NOT_NULL( pObjects );
    GameObject* const pUnit = pObjects->createGameObject( hashed_string( "Unit" ) );
    SW_REQUIRE_NOT_NULL( pUnit );
    PoseModifierComponent* const pModifier = pUnit->addComponent<PoseModifierComponent>();
    SW_REQUIRE_NOT_NULL( pModifier );
    pModifier->setRigPath( test::ScopedScratchDomain::makeID( "gizmo.rig.xml" ).str() );

    RigSaveParams gizmoParams;
    gizmoParams._listTarget.push_back( RigSaveParams::TargetSaveParams{
        hashed_string( "Grip" ), float3{ 0.0f, 1.0f, 0.0f },
        quaternion::Identity
    } );
    RigSaveParams nodeParams;
    nodeParams._listNode.push_back( RigSaveParams::NodeSaveParams{ hashed_string( "Shrink" ), 0.25f, true } );

    stack.suspendHistory(); // Play
    SW_REQUIRE_EQUAL( string( RigSaveParams::kSavedStatus ), RigSaveParams::writeToRigFile( *pModifier, gizmoParams, "Move Rig Target" ) );
    string afterGizmo;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( rigFile, afterGizmo ).has_value() );
    SW_EXPECT_TRUE( afterGizmo != kAuthoringRigText );
    SW_REQUIRE_EQUAL( string( RigSaveParams::kSavedStatus ), RigSaveParams::writeToRigFile( *pModifier, nodeParams, "Save Rig Nodes" ) );
    SW_REQUIRE_EQUAL( string( RigSaveParams::kSavedStatus ), RigSaveParams::writeToRigFile( *pModifier, nodeParams, "Save Rig Nodes" ) ); // 같은 값 — 단계를 남기지 않는다
    stack.resumeHistory();                                                                                                                // Stop

    SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    string text;
    SW_REQUIRE_TRUE( stack.undo() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( rigFile, text ).has_value() );
    SW_EXPECT_EQUAL( afterGizmo, text );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( rigFile, text ).has_value() );
    SW_EXPECT_EQUAL( string( kAuthoringRigText ), text );
}

/** @brief [RigFileRewriteTest] 노드 칸 모으기 — 이름 · 종류 · 가중치 · 켜짐은 빼고, 본 · 대상 칸은 고르기 칸으로, 그 밖은 글로 답한다 */
SW_TEST_CASE( RigFileRewriteTest, CollectsNodeAttributesWithTheirTypes )
{
    vector<RigSaveParams::NodeAttribute> listAttribute;
    RigSaveParamsTestAccess::collectNodeAttributes( getRigNodeRegistry(), kAuthoringRigText, "authoring.rig.xml", hashed_string( "Follow" ), listAttribute );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listAttribute.size() ) );
    SW_EXPECT_EQUAL( string( "bone" ), listAttribute[0]._key );
    SW_EXPECT_TRUE( listAttribute[0]._type == RigNodeAttributeType::Bone );
    SW_EXPECT_EQUAL( string( "target" ), listAttribute[1]._key );
    SW_EXPECT_EQUAL( string( "Grip" ), listAttribute[1]._value );
    SW_EXPECT_TRUE( listAttribute[1]._type == RigNodeAttributeType::Target );
    SW_EXPECT_EQUAL( string( "maintain_offset" ), listAttribute[2]._key );
    SW_EXPECT_TRUE( listAttribute[2]._type == RigNodeAttributeType::Text );

    // 가중치는 노드 표가 고친다 — 칸 목록에 없다.
    RigSaveParamsTestAccess::collectNodeAttributes( getRigNodeRegistry(), kAuthoringRigText, "authoring.rig.xml", hashed_string( "Shrink" ), listAttribute );
    SW_EXPECT_NULL( VectorUtil::findBy<&RigSaveParams::NodeAttribute::_key>( listAttribute, string( "weight" ) ) );
    SW_EXPECT_NOT_NULL( VectorUtil::findBy<&RigSaveParams::NodeAttribute::_key>( listAttribute, string( "scale" ) ) );
}

SW_TEST_FILE_END()
