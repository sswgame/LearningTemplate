// EditorGraphEditModelTest — 노드 그래프 편집 모델의 공용 기반: 새 노드 놓기 · 고름 · 복사와 붙여 넣기 · 지우기 · 되돌리기 글이 그래프 형식과 무관하게 같은 규칙인지 본다(nogpu).
#include "pch.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorGraphEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 디스크 대신 정해 둔 노드 id 들로 그래프를 읽는 시험용 모델입니다. 이웃한 두 노드를 링크로 잇는다. */
    class GraphTestModel final : public EditorGraphAssetEditModel<DialogueGraphAsset>
    {
    public:
        vector<uint32> _listDiskNodeID{ 7 };
        bool           _bDiskMalformed{ false };

        [[nodiscard]] const EditorGraphEditLabels& getEditLabels() const override
        {
            static constexpr EditorGraphEditLabels kLabels{ "Move", "Paste", "Duplicate", "Delete Node", "Delete Link", {} };
            return kLabels;
        }
        /** @brief 노드 하나를 더하고 그 id 를 돌려줍니다. */
        uint32 addNode()
        {
            const uint32 nodeID = appendNode( DialogueAssetNode{} );
            queueEdit( "Add" );
            return nodeID;
        }
        [[nodiscard]] uint32     getSelectedID() const { return _editState.getSelectedNodeID(); }
        [[nodiscard]] static LinkEnds decodeEnds( const DialogueAssetLink& link ) { return LinkEnds{ DialogueGraphAsset::decodePinNodeID( link._fromPin ), DialogueGraphAsset::decodePinNodeID( link._toPin ) }; }

    private:
        expected<ReadResult, string> readDocument( string_view /*path*/, DialogueGraphAsset& outStaged, string& /*outStatus*/ ) const override
        {
            if ( _bDiskMalformed )
                return sw::unexpected( string{ "malformed" } );
            for ( const uint32 nodeID : _listDiskNodeID )
            {
                if ( outStaged._listNode.empty() == false )
                    outStaged._listLink.push_back( DialogueAssetLink{ nodeID, DialogueGraphAsset::encodeOutputPin( outStaged._listNode.back()._id ), DialogueGraphAsset::encodeInputPin( nodeID ) } );
                DialogueAssetNode node{};
                node._id       = nodeID;
                node._position = float2{ static_cast<float32>( nodeID ), 0.0f };
                outStaged._listNode.push_back( node );
            }
            return ReadResult::Read;
        }
        [[nodiscard]] bool readSnapshot( string_view text, DialogueGraphAsset& outGraph ) const override { return ReflectedXMLFile::restoreAssetFromSnapshotText( text, "<graph test>", outGraph ); }
        void               fillDefaultNodes( DialogueGraphAsset& inoutGraph ) const override
        {
            DialogueAssetNode node{};
            node._id = 1;
            inoutGraph._listNode.push_back( node );
        }
        [[nodiscard]] LinkEnds getLinkEnds( const DialogueAssetLink& link ) const override { return decodeEnds( link ); }
        void                   setLinkEnds( DialogueAssetLink& inoutLink, const LinkEnds& ends ) const override
        {
            inoutLink._fromPin = DialogueGraphAsset::encodeOutputPin( ends._fromNode );
            inoutLink._toPin   = DialogueGraphAsset::encodeInputPin( ends._toNode );
        }
    };

    /** @brief 노드 @p listNodeID 를 읽은 모델에 편집 알림을 세는 창구를 단 묶음입니다. */
    struct GraphTestFixture
    {
        uint32               _editCount{ 0 };
        string               _lastLabel{};
        DocumentEditRecorder _recorder;
        GraphTestModel       _model{};

        explicit GraphTestFixture( vector<uint32> listNodeID )
            : _recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view label )
        {
            ++_editCount;
            _lastLabel = string{ label };
        } ) }
        {
            _model._listDiskNodeID = std::move( listNodeID );
            _model.setDocumentEditRecorder( _recorder );
            SW_EXPECT_TRUE( _model.loadDocument( "probe" ) == ReadResult::Read );
        }
    };
} // namespace

/** @brief [EditorGraphEditModelTest] 더한 노드는 바로 고른 노드이고 다음 캔버스 프레임 한 번만 "놓는 중" 이다. 그 프레임의 캔버스 자리는 데이터를 덮지 않고, 한 그리기의 편집은 알림 하나다 */
SW_TEST_CASE( EditorGraphEditModelTest, AddedNodeIsPlacedForOneFrame )
{
    GraphTestFixture  bench{ { 7 } };
    GraphTestModel& model  = bench._model;
    const uint32    nodeID = model.addNode();
    SW_EXPECT_EQUAL( 8u, nodeID );
    SW_EXPECT_EQUAL( nodeID, model.getSelectedID() );
    SW_EXPECT_TRUE( model.hasPendingPlacement() );
    SW_EXPECT_FALSE( model.isPlacingNode( 1 ) ); // 더한 프레임에는 아직 그리지 않았다

    model.beginCanvasFrame();
    SW_EXPECT_TRUE( model.isPlacingNode( 1 ) );
    SW_EXPECT_FALSE( model.isPlacingNode( 0 ) );
    const float2 placed = model.getNodePosition( 1 );
    model.recordNodePosition( 1, float2{ 900.0f, 900.0f } );
    SW_EXPECT_TRUE( model.getNodePosition( 1 )._x == placed._x );
    model.publishEdit();
    model.publishEdit(); // 남은 편집이 없으면 알리지 않는다
    SW_EXPECT_EQUAL( 1u, bench._editCount );
    SW_EXPECT_TRUE( bench._lastLabel == "Add" );

    model.beginCanvasFrame();
    SW_EXPECT_FALSE( model.isPlacingAnyNode() );
    model.recordNodePosition( 1, placed + float2{ 0.0f, 5.0f } ); // 한 축만 옮겨도 옮긴 것이다
    model.publishEdit();
    SW_EXPECT_EQUAL( 2u, bench._editCount );
    SW_EXPECT_TRUE( bench._lastLabel == "Move" );
}

/** @brief [EditorGraphEditModelTest] 노드와 링크는 하나만 고르고, 모르는 id(주석 상자)는 고름을 바꾸지 않는다. 지운 것은 고름에서 빠져 같은 id 를 다시 받은 새 노드가 고른 노드가 되지 않는다 */
SW_TEST_CASE( EditorGraphEditModelTest, SelectionFollowsOnlyLivingItems )
{
    GraphTestFixture  bench{ { 7, 8 } };
    GraphTestModel& model = bench._model;
    model.selectNodeByID( 8 );
    model.selectNodeByID( 0x40000001u );
    SW_EXPECT_EQUAL( 8u, model.getSelectedID() );
    model.selectLinkByID( 8 ); // 두 노드를 이은 링크의 id 도 8 이다
    SW_EXPECT_NULL( model.editSelectedNode() );
    SW_EXPECT_NOT_NULL( model.editSelectedLink() );

    model.selectNodeByID( 8 );
    SW_EXPECT_EQUAL( 0u, model.getSelectedLinkID() );
    model.applyRemovals( {}, { 8 } );
    SW_EXPECT_EQUAL( EditorGraphEditState::kNoNode, model.getSelectedID() );
    SW_EXPECT_TRUE( model.getGraph()._listLink.empty() ); // 지운 노드에 닿은 링크도 사라진다
    model.publishEdit();
    SW_EXPECT_EQUAL( 1u, bench._editCount );
    SW_EXPECT_TRUE( bench._lastLabel == "Delete Node" );
}

/** @brief [EditorGraphEditModelTest] 노드 하나의 조각도 복사 글을 지나 붙는다(저장 검사로 거절하지 않는다). 붙인 노드 · 링크는 새 id 를 받고 조각 안의 링크만 따라온다 */
SW_TEST_CASE( EditorGraphEditModelTest, PastedFragmentGetsNewIDs )
{
    GraphTestFixture  bench{ { 7, 8, 9 } };
    GraphTestModel& model = bench._model;
    vector<uint32>  listCopied{ 8, 9 };
    const string    text = EditorNodeGraphRules::copyNodes( model, listCopied );
    SW_REQUIRE_FALSE( text.empty() );
    SW_REQUIRE_TRUE( EditorNodeGraphRules::pasteNodes( model, text, float2{ 100.0f, 50.0f } ) ); // 시작 노드가 없는 조각이다

    SW_REQUIRE_EQUAL( 5u, model.getNodeCount() );
    SW_EXPECT_EQUAL( 10u, model.makeNodeID( 3 ) );
    SW_EXPECT_EQUAL( 11u, model.makeNodeID( 4 ) );
    SW_EXPECT_NEAR( 100.0f, model.getNodePosition( 3 )._x, MathUtil::kLooseEpsilon );
    SW_EXPECT_EQUAL( 10u, model.getSelectedID() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, model.getGraph()._listLink.size() ); // 7 → 8 은 조각 밖이라 따라오지 않는다
    const DialogueAssetLink& pasted = model.getGraph()._listLink.back();
    SW_EXPECT_EQUAL( 10u, pasted._id );
    SW_EXPECT_EQUAL( 10u, GraphTestModel::decodeEnds( pasted )._fromNode );
    SW_EXPECT_EQUAL( 11u, GraphTestModel::decodeEnds( pasted )._toNode );
    model.publishEdit();
    SW_EXPECT_TRUE( bench._lastLabel == "Paste" );

    EditorNodeGraphRules::duplicateNodes( model, vector<uint32>{ 7 } );
    model.publishEdit();
    SW_EXPECT_TRUE( bench._lastLabel == "Duplicate" );
}

/** @brief [EditorGraphEditModelTest] 읽지 못한 문서 · 되돌리기 글은 편집 중인 그래프와 고름을 그대로 둔다. 저장 검사에 지는 중간 상태의 글은 돌아오고, 빈 글은 기본 노드로 시작한다 */
SW_TEST_CASE( EditorGraphEditModelTest, UnreadableTextKeepsTheGraph )
{
    GraphTestFixture  bench{ { 7, 8 } };
    GraphTestModel& model = bench._model;
    model.selectNodeByID( 8 );
    model._bDiskMalformed = true;
    SW_EXPECT_TRUE( model.loadDocument( "probe" ) == ReadResult::Invalid );
    SW_EXPECT_EQUAL( 2u, model.getNodeCount() );
    SW_EXPECT_EQUAL( 8u, model.getSelectedID() );

    const string text = model.captureText(); // 시작 노드가 없어 저장은 거절되는 그래프다
    model.applyRemovals( {}, { 7 } );
    SW_EXPECT_TRUE( model.applyText( text ) );
    SW_EXPECT_EQUAL( 2u, model.getNodeCount() );
    SW_EXPECT_EQUAL( 8u, model.getSelectedID() ); // 되돌린 그래프에 남아 있으면 이어 고른다

    SW_EXPECT_LOG( "EditorGraphEditModel.UndoSnapshotUnreadable" );
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "Serialization.NotRead" );
    SW_EXPECT_FALSE( model.applyText( "<DialogueGraphAsset><_listNode>" ) );
    SW_EXPECT_EQUAL( 2u, model.getNodeCount() );

    SW_EXPECT_TRUE( model.applyText( "" ) );
    SW_EXPECT_EQUAL( 1u, model.getNodeCount() );
    SW_EXPECT_EQUAL( EditorGraphEditState::kNoNode, model.getSelectedID() );
}

SW_TEST_FILE_END()
