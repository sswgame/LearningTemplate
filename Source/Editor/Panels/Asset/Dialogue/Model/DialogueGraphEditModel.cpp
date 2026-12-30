#include "pch.h"

#include "Editor/Panels/Asset/Dialogue/Model/DialogueGraphEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

namespace sw::editor
{
    namespace
    {
        constexpr float2 kStartNodePosition{ 50.0f, 100.0f }; ///< 새 그래프에 놓는 기본 노드의 자리(그래프 좌표)
        constexpr float2 kDialogueNodePosition{ 250.0f, 100.0f };
        constexpr float2 kChoiceNodePosition{ 650.0f, 100.0f };
        constexpr float2 kActionNodePosition{ 1050.0f, 220.0f };
        constexpr float2 kEndNodePosition{ 1350.0f, 120.0f };
        constexpr float2 kNewNodeOrigin{ 200.0f, 150.0f }; ///< 더한 노드는 여기서부터 번호대로 비스듬히 놓는다
        constexpr int32  kNewNodeStepX = 80;
        constexpr int32  kNewNodeStepY = 60;
    } // namespace

    expected<ReadResult, string> DialogueGraphEditModel::readDocument( const string_view path, DialogueGraphAsset& outStaged, string& /*outStatus*/ ) const
    {
        return EditorToolAssetCommands::loadToolDocument( outStaged, path );
    }

    bool DialogueGraphEditModel::readSnapshot( const string_view text, DialogueGraphAsset& outGraph ) const
    {
        return ReflectedXMLFile::restoreAssetFromSnapshotText( text, "<dialogue graph snapshot>", outGraph );
    }

    bool DialogueGraphEditModel::saveDocument( AssetWriter& writer, const string_view path ) const
    {
        return EditorToolAssetCommands::saveToolDocument( writer, _graph, path );
    }

    const EditorGraphEditLabels& DialogueGraphEditModel::getEditLabels() const
    {
        static constexpr EditorGraphEditLabels kLabels{
            "Move Dialogue Nodes", "Paste Dialogue Nodes", "Duplicate Dialogue Nodes", "Delete Dialogue Node", "Delete Dialogue Link",
            EnumArray<EditorGraphCommentEdit, const utf8*>::makeKeyed( {
                                                                        { EditorGraphCommentEdit::Add, "Add Graph Comment" },
                                                                        { EditorGraphCommentEdit::Rename, "Rename Graph Comment" },
                                                                        { EditorGraphCommentEdit::Move, "Move Graph Comment" },
                                                                        { EditorGraphCommentEdit::Delete, "Delete Graph Comment" },
                                                                        }
               )
        };
        return kLabels;
    }

    void DialogueGraphEditModel::setLinkEnds( DialogueAssetLink& inoutLink, const LinkEnds& ends ) const
    {
        inoutLink._fromPin = DialogueGraphAsset::encodePin( ends._fromNode, DialogueGraphAsset::decodePinOffset( inoutLink._fromPin ) );
        inoutLink._toPin   = DialogueGraphAsset::encodePin( ends._toNode, DialogueGraphAsset::decodePinOffset( inoutLink._toPin ) );
    }

    bool DialogueGraphEditModel::tryDecodePin( const uint32 pinID, bool& outbInput ) const
    {
        if ( findNodeIndexByID( DialogueGraphAsset::decodePinNodeID( pinID ) ).has_value() == false )
            return false;
        outbInput = DialogueGraphAsset::decodePinOffset( pinID ) == DialogueGraphAsset::kPinOffsetIn;
        return true;
    }

    void DialogueGraphEditModel::addNode( const DialogueAssetNodeType type, const optional<float2>& canvasPosition )
    {
        DialogueAssetNode node = makeNewNode( _graph, type, computeNextNodeID() );
        if ( canvasPosition.has_value() )
            node._position = *canvasPosition;
        (void)appendNode( std::move( node ) );
        queueEdit( "Add Dialogue Node" );
    }

    void DialogueGraphEditModel::resetToDefault()
    {
        _editState.reset(); // 고른 노드 · 놓을 노드는 옛 그래프의 것이다
        makeDefaultGraph( _graph );
        queueEdit( "Reset Dialogue Graph" );
    }

    size_t DialogueGraphEditModel::computeBodyPreviewLength( string_view text )
    {
        if ( text.size() <= kBodyPreviewMaxBytes )
            return text.size();
        return StringUtil::floorToUTF8Boundary( text, kBodyPreviewCutBytes );
    }

    void DialogueGraphEditModel::makeDefaultGraph( DialogueGraphAsset& outGraph )
    {
        outGraph._listSpeaker.clear();
        outGraph._listNode.clear();
        outGraph._listLink.clear();
        outGraph._listSpeaker.push_back( DialogueSpeaker{ kNewSpeakerName, 1 } );

        // 본문 · 선택지는 종류 표의 새 노드 값이다(`makeNode`). 이 그래프만의 대사나 사건 이름을 두지 않는다.
        const auto addDefaultNode = [&outGraph]( DialogueAssetNodeType type, const float2& position )
        {
            DialogueAssetNode node = makeNode( type, static_cast<uint32>( outGraph._listNode.size() ) + 1 );
            node._position         = position;
            if ( type == DialogueAssetNodeType::Dialogue )
                node._speaker = 1;
            outGraph._listNode.push_back( std::move( node ) );
        };
        addDefaultNode( DialogueAssetNodeType::Start, kStartNodePosition );
        addDefaultNode( DialogueAssetNodeType::Dialogue, kDialogueNodePosition );
        addDefaultNode( DialogueAssetNodeType::Choice, kChoiceNodePosition );
        addDefaultNode( DialogueAssetNodeType::Action, kActionNodePosition );
        addDefaultNode( DialogueAssetNodeType::End, kEndNodePosition );

        const auto pinIn  = &DialogueGraphAsset::encodeInputPin;
        const auto pinOut = &DialogueGraphAsset::encodeOutputPin;
        outGraph._listLink.push_back( DialogueAssetLink{ 1, pinOut( 1 ), pinIn( 2 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 2, pinOut( 2 ), pinIn( 3 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 3, DialogueGraphAsset::encodeChoicePin( 3, 0 ), pinIn( 5 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 4, DialogueGraphAsset::encodeChoicePin( 3, 1 ), pinIn( 4 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 5, pinOut( 4 ), pinIn( 5 ) } );
    }

    DialogueAssetNode DialogueGraphEditModel::makeNode( DialogueAssetNodeType type, uint32 nodeID )
    {
        DialogueAssetNode node{};
        node._id   = nodeID;
        node._type = type;

        const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( type );
        if ( pInfo == nullptr )
            return node;

        if ( pInfo->_pBodyField != nullptr )
            node.*pInfo->_pBodyField = pInfo->_pDefaultBody;

        node._listChoice.reserve( pInfo->_defaultChoiceCount );
        for ( uint32 choiceIndex = 0; choiceIndex < pInfo->_defaultChoiceCount; ++choiceIndex )
        {
            StringBuilder<constant::buffer::kMax32> choiceBuilder;
            choiceBuilder.append( "Option " );
            choiceBuilder.append( choiceIndex + 1 );
            node._listChoice.emplace_back( choiceBuilder.c_str() );
        }
        return node;
    }

    DialogueAssetNode DialogueGraphEditModel::makeNewNode( const DialogueGraphAsset& graph, DialogueAssetNodeType type, uint32 nodeID )
    {
        DialogueAssetNode       node        = makeNode( type, nodeID );
        const DialogueNodeInfo* pInfo       = DialogueGraphAsset::findNodeInfo( type );
        const bool              bHasSpeaker = pInfo != nullptr && pInfo->_bHasSpeaker;
        if ( bHasSpeaker && graph._listSpeaker.empty() == false )
            node._speaker = graph._listSpeaker.front()._id;
        node._position._x = kNewNodeOrigin._x + static_cast<float32>( ( node._id % 5 ) * kNewNodeStepX );
        node._position._y = kNewNodeOrigin._y + static_cast<float32>( ( node._id % 5 ) * kNewNodeStepY );
        return node;
    }

    void DialogueGraphEditModel::linkPins( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 linkID, uint32 fromPin, uint32 toPin )
    {
        // 출력 핀 하나는 링크 하나다(읽기 검증 `Dialogue.LinkDangling`). 이미 나간 링크가 있으면 새 대상으로 옮긴다 — 머티리얼 그래프의 입력 핀 교체와 같은 꼴이다.
        for ( DialogueAssetLink& link : inoutGraph._listLink )
        {
            if ( link._fromPin != fromPin )
                continue;
            if ( link._toPin == toPin )
                return;
            link._toPin = toPin;
            recorder.notifyEdited( "Link Dialogue Nodes" );
            return;
        }
        decltype( inoutGraph._listLink )::value_type newLink{};
        newLink._id      = linkID;
        newLink._fromPin = fromPin;
        newLink._toPin   = toPin;
        inoutGraph._listLink.push_back( newLink );
        recorder.notifyEdited( "Link Dialogue Nodes" );
    }

    bool DialogueGraphEditModel::renameSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 speakerID, string_view name )
    {
        return recorder.edit( "Rename Dialogue Speaker", [&]
        {
            for ( DialogueSpeaker& speaker : inoutGraph._listSpeaker )
            {
                if ( speaker._id != speakerID )
                    continue;
                speaker._name = string{ name };
                return true;
            }
            return false;
        } );
    }

    uint32 DialogueGraphEditModel::addSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, string_view name )
    {
        uint32 speakerID = kDialogueNoSpeaker;
        for ( const DialogueSpeaker& speaker : inoutGraph._listSpeaker )
        {
            speakerID = MathUtil::max( speakerID, speaker._id );
        }
        ++speakerID; // 지금 가장 큰 id 의 다음 — 아직 쓰지 않은 id 다
        inoutGraph._listSpeaker.push_back( DialogueSpeaker{ string{ name }, speakerID } );
        recorder.notifyEdited( "Add Dialogue Speaker" );
        return speakerID;
    }

    void DialogueGraphEditModel::removeSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 speakerID )
    {
        VectorUtil::removeIf( inoutGraph._listSpeaker, [speakerID]( const DialogueSpeaker& speaker )
        { return speaker._id == speakerID; } );
        for ( DialogueAssetNode& node : inoutGraph._listNode )
        {
            if ( node._speaker == speakerID )
                node._speaker = kDialogueNoSpeaker;
        }
        recorder.notifyEdited( "Remove Dialogue Speaker" );
    }

    void DialogueGraphEditModel::setNodeText( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view text )
    {
        inoutNode._text = string{ text };
        recorder.notifyEdited( "Edit Dialogue Node" );
    }

    void DialogueGraphEditModel::setNodeCondition( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view condition )
    {
        inoutNode._condition = string{ condition };
        recorder.notifyEdited( "Edit Dialogue Node" );
    }

    bool DialogueGraphEditModel::setChoiceText( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, size_t choiceIndex, string_view text )
    {
        return recorder.edit( "Edit Dialogue Node", [&]
        {
            if ( choiceIndex >= inoutNode._listChoice.size() )
                return false;
            inoutNode._listChoice[choiceIndex] = string{ text };
            return true;
        } );
    }

    void DialogueGraphEditModel::setNodeSpeaker( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, uint32 speakerID )
    {
        inoutNode._speaker = speakerID;
        recorder.notifyEdited( "Edit Dialogue Node" );
    }

    void DialogueGraphEditModel::setNodeActionCommand( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view command )
    {
        inoutNode._actionCommand = string{ command };
        recorder.notifyEdited( "Edit Dialogue Node" );
    }

    void DialogueGraphEditModel::removeChoice( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, DialogueAssetNode& inoutNode, size_t choiceIndex )
    {
        if ( choiceIndex >= inoutNode._listChoice.size() )
            return;
        const uint32 removedPin = DialogueGraphAsset::encodeChoicePin( inoutNode._id, static_cast<int32>( choiceIndex ) );
        VectorUtil::removeIf( inoutGraph._listLink, [removedPin]( const DialogueAssetLink& link )
        { return link._fromPin == removedPin; } );
        // 뒤 선택지의 링크는 번호가 하나 당겨진다 — 그대로 두면 다른 선택지를 가리키거나 없는 핀이 된다.
        for ( size_t index = choiceIndex + 1; index < inoutNode._listChoice.size(); ++index )
        {
            const uint32 oldPin = DialogueGraphAsset::encodeChoicePin( inoutNode._id, static_cast<int32>( index ) );
            const uint32 newPin = DialogueGraphAsset::encodeChoicePin( inoutNode._id, static_cast<int32>( index ) - 1 );
            for ( DialogueAssetLink& link : inoutGraph._listLink )
            {
                if ( link._fromPin == oldPin )
                    link._fromPin = newPin;
            }
        }
        VectorUtil::removeAt( inoutNode._listChoice, choiceIndex );
        recorder.notifyEdited( "Edit Dialogue Node" );
    }

    void DialogueGraphEditModel::addChoice( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view text )
    {
        if ( inoutNode._listChoice.size() >= static_cast<size_t>( DialogueGraphAsset::getMaxChoiceCount() ) )
            return; // 더 넣으면 핀이 없는 선택지가 되고 저장한 파일을 읽기 검증이 거절한다
        inoutNode._listChoice.push_back( string{ text } );
        recorder.notifyEdited( "Edit Dialogue Node" );
    }
} // namespace sw::editor
