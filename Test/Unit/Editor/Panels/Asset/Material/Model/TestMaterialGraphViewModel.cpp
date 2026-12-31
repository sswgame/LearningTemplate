#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/expected.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/Material/Model/MaterialGraphViewModel.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestMaterialGraphViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct MaterialGraphViewModelTestUtil
    {
        /** @brief 곱하기 둘과 출력이 있는 모델입니다(핀 표가 등록표에서 온다). */
        static void addThreeNodes( MaterialGraphViewModel& model )
        {
            SW_EXPECT_TRUE( model.addNode( "Multiply", float2{ 0.0f, 0.0f } ) );
            SW_EXPECT_TRUE( model.addNode( "Multiply", float2{ 100.0f, 0.0f } ) );
            SW_EXPECT_TRUE( model.addNode( "Output", float2{ 200.0f, 0.0f } ) );
        }

        static constexpr const utf8* kDocumentPath = "game/x/materials/a.materialgraph.xml";

        /** @brief 그리기가 하듯 갱신을 거듭 불러 지금까지의 편집을 모두 컴파일합니다. 시한이 지나면 false 입니다. */
        [[nodiscard]] static bool finishCompile( MaterialGraphViewModel& model, string_view documentPath = kDocumentPath )
        {
            return test::TestRunner::waitUntil( [&model, documentPath]()
            {
                model.refreshCompile( documentPath );
                return model.isCompiling() == false;
            } );
        }

        /** @brief 미리보기 씬의 구에 걸린 머티리얼 경로입니다. 아직 걸지 않았으면 빈 글입니다. */
        static string findPreviewMaterialPath( const Scene& scene )
        {
            for ( const MeshComponent* pMesh : scene.getObjectManager()->getPrimitiveRegistry().getAll() )
            {
                if ( pMesh != nullptr )
                    return string{ pMesh->getMaterialPath().view() };
            }
            return {};
        }
    };
} // namespace

/** @brief [MaterialGraphViewModelTest] 새 노드 이름은 종류 이름 + 겹치지 않는 번호이고 없는 종류는 넣지 않는다 */
SW_TEST_CASE( MaterialGraphViewModelTest, AddNodeNamesUniquelyAndRejectsUnknownTypes )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    SW_EXPECT_EQUAL( string( "Multiply1" ), model.getGraph()._listNode[0]._name );
    SW_EXPECT_EQUAL( string( "Multiply2" ), model.getGraph()._listNode[1]._name );
    SW_EXPECT_FALSE( model.addNode( "NoSuchType", float2{ 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, model.getGraph()._listNode.size() );
}

/** @brief [MaterialGraphViewModelTest] 입력 핀 하나는 링크 하나만 받고, 고리를 만드는 연결은 거절한다 */
SW_TEST_CASE( MaterialGraphViewModelTest, ConnectReplacesLinkAndRejectsCycle )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    const uint32 outFirst  = model.makeOutputPinID( 0, 0 );
    const uint32 outSecond = model.makeOutputPinID( 1, 0 );
    const uint32 inFirstA  = model.makeInputPinID( 0, 0 );
    const uint32 inSecondA = model.makeInputPinID( 1, 0 );
    const uint32 inOutput  = model.makeInputPinID( 2, 0 );

    SW_EXPECT_TRUE( model.connectPins( outFirst, inSecondA ) );
    SW_EXPECT_FALSE( model.connectPins( outSecond, inFirstA ) ); // 1 → 2 → 1
    SW_EXPECT_TRUE( model.getGraph()._listNode[0]._listLink.empty() );

    SW_EXPECT_TRUE( model.connectPins( outFirst, inOutput ) );
    SW_EXPECT_TRUE( model.connectPins( outSecond, inOutput ) );
    SW_REQUIRE_TRUE( model.getGraph()._listNode[2]._listLink.size() == 1 );
    SW_EXPECT_EQUAL( string( "Multiply2" ), model.getGraph()._listNode[2]._listLink[0]._fromNode );
}

/** @brief [MaterialGraphViewModelTest] 노드를 지우면 그 노드를 읽던 링크도 사라진다 */
SW_TEST_CASE( MaterialGraphViewModelTest, RemoveNodeDropsLinksReadingIt )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    SW_EXPECT_TRUE( model.connectPins( model.makeOutputPinID( 0, 0 ), model.makeInputPinID( 2, 0 ) ) );
    model.applyRemovals( {}, { model.makeNodeID( 0 ) } );
    SW_REQUIRE_TRUE( model.getGraph()._listNode.size() == 2 );
    SW_EXPECT_TRUE( model.getGraph()._listNode[1]._listLink.empty() );
}

/** @brief [MaterialGraphViewModelTest] 캔버스 링크 표는 잇기 · 끊기 · 노드 지우기를 따라간다 */
SW_TEST_CASE( MaterialGraphViewModelTest, CanvasLinksFollowEdits )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    const uint32 outFirst = model.makeOutputPinID( 0, 0 );
    const uint32 inOutput = model.makeInputPinID( 2, 0 );
    model.beginCanvasFrame();
    SW_EXPECT_TRUE( model.getCanvasLinks().empty() );

    SW_REQUIRE_TRUE( model.connectPins( outFirst, inOutput ) );
    model.beginCanvasFrame();
    SW_REQUIRE_TRUE( model.getCanvasLinks().size() == 1 );
    SW_EXPECT_EQUAL( inOutput, model.getCanvasLinks()[0]._inputPin );
    SW_EXPECT_EQUAL( outFirst, model.getCanvasLinks()[0]._outputPin );

    SW_EXPECT_TRUE( model.disconnectInputPin( inOutput ) );
    model.beginCanvasFrame();
    SW_EXPECT_TRUE( model.getCanvasLinks().empty() );

    SW_REQUIRE_TRUE( model.connectPins( outFirst, inOutput ) );
    model.applyRemovals( {}, { model.makeNodeID( 0 ) } );
    model.beginCanvasFrame();
    SW_EXPECT_TRUE( model.getCanvasLinks().empty() );
}

/** @brief [MaterialGraphViewModelTest] 앞 노드를 지워도 남은 노드의 캔버스 id 는 그대로이고, 지운 id 는 다른 노드를 가리키지 않는다 */
SW_TEST_CASE( MaterialGraphViewModelTest, NodeIDSurvivesRemovalOfEarlierNode )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    const uint32 firstID  = model.makeNodeID( 0 );
    const uint32 secondID = model.makeNodeID( 1 );
    const uint32 outputID = model.makeNodeID( 2 );
    model.applyRemovals( {}, { firstID } );
    SW_REQUIRE_TRUE( model.getGraph()._listNode.size() == 2 );
    SW_EXPECT_EQUAL( secondID, model.makeNodeID( 0 ) );
    SW_EXPECT_EQUAL( outputID, model.makeNodeID( 1 ) );
    SW_EXPECT_FALSE( model.findNodeIndexByID( firstID ).has_value() );

    model.selectNodeByID( outputID );
    SW_EXPECT_TRUE( model.findSelectedNodeIndex() == optional<uint32>{ 1 } );
    SW_REQUIRE_TRUE( model.addNode( "Multiply", float2{ 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( model.makeNodeID( 2 ) != firstID ); // 지운 id 를 새 노드에 다시 주면 캔버스가 지운 노드의 상태를 붙인다
}

/** @brief [MaterialGraphViewModelTest] 에셋 설정은 경로로 넣어도 정체성 참조로 적히고 경로로 보인다. 글 설정은 넣은 글 그대로다 */
SW_TEST_CASE( MaterialGraphViewModelTest, AssetSettingIsWrittenByIdentityAndShownAsPath )
{
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ *AssetGUID::tryParse( "0000000000000000000000000000f1e7" ), "game/x/shaders/bands.hlsli" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };
    MaterialGraphViewModel       model;
    SW_REQUIRE_TRUE( model.addNode( "CustomFunction", float2{ 0.0f, 0.0f } ) );
    model.setValue( 0, "File", "game/x/shaders/bands.hlsli" );
    model.setValue( 0, "Function", "computeBands" );
    const MaterialGraphNodeDef& node = model.getGraph()._listNode[0];
    SW_REQUIRE_TRUE( node.findValue( "File" ) != nullptr );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000f1e7" ), node.findValue( "File" )->_value );
    SW_EXPECT_EQUAL( string( "game/x/shaders/bands.hlsli" ), model.readValue( 0, "File", "" ) );
    SW_EXPECT_EQUAL( string( "computeBands" ), model.readValue( 0, "Function", "" ) );
}

/** @brief [MaterialGraphViewModelTest] 되돌리기 글로 돌아가면 사본과 핀 표가 함께 돌아온다 */
SW_TEST_CASE( MaterialGraphViewModelTest, RestoreBringsBackGraphAndPins )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    const size_t outputPinCount = model.getInputPins( 2 ).size(); // 출력 노드의 핀 수는 등록표가 정한다 — 숫자를 적지 않는다
    SW_REQUIRE_TRUE( outputPinCount > 0 );
    const string snapshot = model.captureText();
    model.applyRemovals( {}, { model.makeNodeID( 2 ) } );
    SW_REQUIRE_TRUE( model.applyText( snapshot ) );
    SW_REQUIRE_TRUE( model.getGraph()._listNode.size() == 3 );
    SW_EXPECT_EQUAL( outputPinCount, model.getInputPins( 2 ).size() );
}

/** @brief [MaterialGraphViewModelTest] 읽지 못한 파일은 열려 있던 그래프 · 핀 표 · 고름을 그대로 둔다 */
SW_TEST_CASE( MaterialGraphViewModelTest, FailedLoadKeepsOpenGraph )
{
    MaterialGraphViewModel model;
    MaterialGraphViewModelTestUtil::addThreeNodes( model );
    model.selectNodeByID( model.makeNodeID( 1 ) );
    const size_t outputPinCount = model.getInputPins( 2 ).size();
    SW_EXPECT_TRUE( model.loadDocument( "engine/tests/missing.materialgraph.xml" ) == ReadResult::Invalid );
    SW_REQUIRE_TRUE( model.getGraph()._listNode.size() == 3 );
    SW_EXPECT_EQUAL( string( "Multiply2" ), model.getGraph()._listNode[1]._name );
    SW_EXPECT_EQUAL( outputPinCount, model.getInputPins( 2 ).size() );
    SW_EXPECT_TRUE( model.findSelectedNodeIndex() == optional<uint32>{ 1 } );
}

/** @brief [MaterialGraphViewModelTest] 컴파일 문제는 노드 이름과 함께 모델에 남고 값을 채우면 사라진다 */
SW_TEST_CASE( MaterialGraphViewModelTest, IssuesFollowEdits )
{
    MaterialGraphViewModel model;
    SW_EXPECT_TRUE( model.addNode( "Output", float2{ 0.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_REQUIRE_TRUE( model.getIssues().size() == 1 );
    SW_EXPECT_EQUAL( string( "MissingPin" ), model.getIssues()[0]._id );
    SW_EXPECT_EQUAL( string( "Output1" ), model.getIssues()[0]._nodeName );

    model.setValue( 0, "BaseColor", "1 0 0" );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_EXPECT_TRUE( model.getIssues().empty() );
}

/**
 * @brief [MaterialGraphViewModelTest] 컴파일은 갱신이 넘기고 뒤의 갱신이 받는다. 도는 동안의 편집은 이어서 컴파일되고, 그동안 앞 문제 목록은 남는다
 * @details 변이: `refreshCompile` 이 그 자리에서 컴파일하면 첫 단언이, 도는 동안의 편집을 잃으면 마지막 단언이 진다.
 */
SW_TEST_CASE( MaterialGraphViewModelTest, EditsDuringACompileAreCompiledNext )
{
    MaterialGraphViewModel model;
    SW_EXPECT_TRUE( model.addNode( "Output", float2{ 0.0f, 0.0f } ) );
    model.refreshCompile( MaterialGraphViewModelTestUtil::kDocumentPath );
    SW_EXPECT_TRUE( model.isCompiling() );
    SW_EXPECT_TRUE( model.getIssues().empty() );

    model.addNode( "Multiply", float2{ 0.0f, 0.0f } ); // 도는 컴파일의 사본에는 없는 편집이다
    model.setValue( 0, "BaseColor", "1 0 0" );
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&model]()
    {
        model.refreshCompile( MaterialGraphViewModelTestUtil::kDocumentPath );
        return model.getIssues().empty() == false; // 앞 사본의 결과(빠진 핀)를 먼저 받는다
    } ) );
    SW_EXPECT_TRUE( model.isCompiling() );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_EXPECT_FALSE( ContainerUtil::containsIf( model.getIssues(), []( const MaterialGraphIssue& issue )
    { return issue._nodeName == "Output1"; } ) );
}

/** @brief [MaterialGraphViewModelTest] 노드 종류 표를 갈아 끼우면 도는 컴파일을 버리고 새 표로 다시 컴파일한다 */
SW_TEST_CASE( MaterialGraphViewModelTest, NewPackTypesRestartTheCompile )
{
    MaterialGraphViewModel model;
    SW_EXPECT_TRUE( model.addNode( "Output", float2{ 0.0f, 0.0f } ) );
    model.setValue( 0, "BaseColor", "1 0 0" );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    const uint64 generation = model.getCanvasIssueGeneration();

    model.reloadPackTypes( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath() );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&model]()
    {
        model.updatePackTypes();
        return model.isReady();
    } ) );
    SW_EXPECT_TRUE( model.isCompiling() );
    SW_EXPECT_NOT_NULL( model.getNodeTypes().find( "HeightTint" ) ); // testbed.matnodes.xml 이 더하는 종류
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_EXPECT_TRUE( model.getCanvasIssueGeneration() > generation );
    SW_EXPECT_TRUE( model.getIssues().empty() );
}

/** @brief [MaterialGraphViewModelTest] 캔버스 문제 목록은 노드 id 로 옮겨 두고, 번호는 다시 컴파일한 때만 오른다 */
SW_TEST_CASE( MaterialGraphViewModelTest, CanvasIssuesRebuildOnlyWhenCompiled )
{
    MaterialGraphViewModel model;
    SW_EXPECT_TRUE( model.addNode( "Output", float2{ 0.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    const uint64 generation = model.getCanvasIssueGeneration();
    SW_REQUIRE_TRUE( model.getCanvasIssues().size() == 1 );
    SW_EXPECT_EQUAL( model.makeNodeID( 0 ), model.getCanvasIssues()[0]._nodeID );

    model.refreshCompile( MaterialGraphViewModelTestUtil::kDocumentPath ); // 고친 것이 없으면 그대로다
    SW_EXPECT_FALSE( model.isCompiling() );
    SW_EXPECT_EQUAL( generation, model.getCanvasIssueGeneration() );

    model.setValue( 0, "BaseColor", "1 0 0" );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_EXPECT_TRUE( model.getCanvasIssueGeneration() > generation );
    SW_EXPECT_TRUE( model.getCanvasIssues().empty() );
}

/** @brief [MaterialGraphViewModelTest] 노드 넣기 한 번은 그리기 끝(publishEdit)에 알림 한 번이고, 이름은 모델이 정한다(감사 E-16) */
SW_TEST_CASE( MaterialGraphViewModelTest, AddNodeNotifiesOnceWithModelName )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    MaterialGraphViewModel     model;
    model.setDocumentEditRecorder( recorder );
    SW_REQUIRE_TRUE( model.addNode( "Multiply", float2{ 0.0f, 0.0f } ) );
    model.publishEdit();
    model.publishEdit();
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Add Material Graph Node" );
}

/** @brief [MaterialGraphViewModelTest] 창에서 Custom 노드를 넣고 입력 · 본문을 적으면 핀이 생기고 컴파일되며, 깨진 본문은 그 노드의 문제가 된다 */
SW_TEST_CASE( MaterialGraphViewModelTest, CustomNodeIsAuthoredInTheWindow )
{
    MaterialGraphViewModel model;
    SW_REQUIRE_TRUE( model.addNode( "Custom", float2{ 0.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( model.addNode( "Output", float2{ 300.0f, 0.0f } ) );
    model.setValue( 0, "Inputs", "Gain:float=0.5" );
    model.setValue( 0, "Output", "float3" );
    model.setValue( 0, "Body", "return float3( Gain, Gain, Gain );" );
    SW_REQUIRE_TRUE( model.getInputPins( 0 ).size() == 1 );
    SW_EXPECT_EQUAL( string( "Gain" ), model.getInputPins( 0 )[0]._name );
    SW_EXPECT_EQUAL( string( "0.5" ), model.getInputPins( 0 )[0]._default );

    uint32 baseColorSlot = 0;
    while ( baseColorSlot < model.getInputPins( 1 ).size() && model.getInputPins( 1 )[baseColorSlot]._name != "BaseColor" )
    {
        ++baseColorSlot;
    }
    SW_REQUIRE_TRUE( baseColorSlot < model.getInputPins( 1 ).size() );
    SW_REQUIRE_TRUE( model.connectPins( model.makeOutputPinID( 0, 0 ), model.makeInputPinID( 1, baseColorSlot ) ) );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_EXPECT_TRUE( model.getIssues().empty() );

    model.setValue( 0, "Body", "return float3( Gain, Gain, Gain ); }" );
    SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model ) );
    SW_REQUIRE_TRUE( model.getIssues().empty() == false );
    SW_EXPECT_EQUAL( string( "BadCustom" ), model.getIssues()[0]._id );
    SW_EXPECT_EQUAL( string( "Custom1" ), model.getIssues()[0]._nodeName );
}

/** @brief [MaterialGraphViewModelTest] 팩 노드 종류는 다시 읽기를 시작한 자리가 아니라 `updatePackTypes` 가 올린다 — 그 전에는 준비 전이다 */
SW_TEST_CASE( MaterialGraphViewModelTest, PackTypesApplyOnUpdate )
{
    MaterialGraphViewModel model;
    model.reloadPackTypes( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath() );
    SW_EXPECT_FALSE( model.isReady() ); // 모으기는 워커가 해도 올리기 전이다
    // 게임 스레드의 그리기처럼 물어 올린다(작업 시스템이 있으면 모으기가 워커에서 끝난다).
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&model]()
    {
        model.updatePackTypes();
        return model.isReady();
    } ) );
    SW_EXPECT_TRUE( model.addNode( "HeightTint", float2{ 0.0f, 0.0f } ) ); // testbed.matnodes.xml 이 더하는 종류
}

/**
 * @brief [MaterialGraphViewModelTest] 미리보기 파일은 워커가 쓰고 다 쓴 뒤의 갱신이 구에 건다. 쓰는 사이 다른 문서로 바뀌면 앞 문서의 결과는 걸지 않는다
 * @details 변이: `refreshPreview` 가 그 자리에서 쓰고 걸면 첫 단언이, 끝난 결과를 문서를 보지 않고 걸면 기다리는 동안의 단언이 진다.
 */
SW_TEST_CASE( MaterialGraphViewModelTest, PreviewFilesAreAppliedAfterTheWorkerWroteThem )
{
    SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    Scene* const pScene = pSceneManager->createPreviewScene( "MaterialGraphPreview" );
    SW_REQUIRE_NOT_NULL( pScene );
    {
        MaterialGraphViewModel model;
        model.populatePreview( *pScene );
        SW_EXPECT_TRUE( model.addNode( "Output", float2{ 0.0f, 0.0f } ) );
        model.setValue( 0, "BaseColor", "1 0 0" );
        SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model, "game/x/materials/first.materialgraph.xml" ) );
        model.refreshPreview( pScene, "game/x/materials/first.materialgraph.xml" );
        SW_EXPECT_TRUE( MaterialGraphViewModelTestUtil::findPreviewMaterialPath( *pScene ).empty() );

        model.setValue( 0, "BaseColor", "0 1 0" );
        SW_REQUIRE_TRUE( MaterialGraphViewModelTestUtil::finishCompile( model, "game/x/materials/second.materialgraph.xml" ) );
        bool bFirstApplied = false;
        SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&model, &bFirstApplied, pScene]()
        {
            model.refreshPreview( pScene, "game/x/materials/second.materialgraph.xml" );
            const string path = MaterialGraphViewModelTestUtil::findPreviewMaterialPath( *pScene );
            bFirstApplied     = bFirstApplied || StringUtil::contains( path, "/first_" );
            return StringUtil::contains( path, "/second_" );
        } ) );
        SW_EXPECT_FALSE( bFirstApplied );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

SW_TEST_FILE_END()
