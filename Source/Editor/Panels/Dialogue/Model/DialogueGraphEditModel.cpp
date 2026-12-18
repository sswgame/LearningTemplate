#include "pch.h"

#include "Editor/Panels/Dialogue/Model/DialogueGraphEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Dialogue/DialogueCursor.h"

namespace sw::editor
{
    ToolAssetLoadResult DialogueGraphEditModel::loadGraph( DialogueGraphAsset& outGraph, const string_view path )
    {
        return EditorToolAssetCommands::loadToolDocument( outGraph, path );
    }

    bool DialogueGraphEditModel::saveGraph( AssetWriter& writer, const DialogueGraphAsset& graph, const string_view path )
    {
        return EditorToolAssetCommands::saveToolDocument( writer, graph, path );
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
        outGraph._listSpeaker.push_back( DialogueSpeaker{ 1, "Elder" } );

        DialogueAssetNode startNode{};
        startNode._id          = 1;
        startNode._type        = DialogueAssetNodeKind::Start;
        startNode._position._x = 50.0f;
        startNode._position._y = 100.0f;
        outGraph._listNode.push_back( startNode );

        DialogueAssetNode dialogueNode{};
        dialogueNode._id          = 2;
        dialogueNode._type        = DialogueAssetNodeKind::Dialogue;
        dialogueNode._speaker     = 1;
        dialogueNode._text        = "Greetings adventurer! The ancient ruins ahead are full of peril.";
        dialogueNode._position._x = 250.0f;
        dialogueNode._position._y = 100.0f;
        outGraph._listNode.push_back( dialogueNode );

        DialogueAssetNode choiceNode{};
        choiceNode._id          = 3;
        choiceNode._type        = DialogueAssetNodeKind::Choice;
        choiceNode._text        = "How do you respond?";
        choiceNode._listChoice  = { "I am ready for any challenge!", "Could you give me some supplies first?" };
        choiceNode._position._x = 650.0f;
        choiceNode._position._y = 100.0f;
        outGraph._listNode.push_back( choiceNode );

        DialogueAssetNode actionNode{};
        actionNode._id            = 4;
        actionNode._type          = DialogueAssetNodeKind::Action;
        actionNode._actionCommand = "event(give_healing_potion)";
        actionNode._position._x   = 1050.0f;
        actionNode._position._y   = 220.0f;
        outGraph._listNode.push_back( actionNode );

        DialogueAssetNode endNode{};
        endNode._id          = 5;
        endNode._type        = DialogueAssetNodeKind::End;
        endNode._position._x = 1350.0f;
        endNode._position._y = 120.0f;
        outGraph._listNode.push_back( endNode );

        const auto pinIn = []( uint32 nodeID )
        { return DialogueGraphAsset::encodePin( nodeID, DialogueGraphAsset::kPinOffsetIn ); };
        const auto pinOut = []( uint32 nodeID )
        { return DialogueGraphAsset::encodePin( nodeID, DialogueGraphAsset::kPinOffsetOut ); };
        outGraph._listLink.push_back( DialogueAssetLink{ 1, pinOut( 1 ), pinIn( 2 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 2, pinOut( 2 ), pinIn( 3 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 3, DialogueGraphAsset::encodeChoicePin( 3, 0 ), pinIn( 5 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 4, DialogueGraphAsset::encodeChoicePin( 3, 1 ), pinIn( 4 ) } );
        outGraph._listLink.push_back( DialogueAssetLink{ 5, pinOut( 4 ), pinIn( 5 ) } );
    }

    void DialogueGraphEditModel::addNode( DialogueGraphAsset& inoutGraph, DialogueAssetNodeKind type, uint32 nodeID )
    {
        DialogueAssetNode       node        = DialogueCursor::makeNode( type, nodeID );
        const DialogueNodeInfo* pInfo       = DialogueGraphAsset::findNodeInfo( type );
        const bool              bHasSpeaker = pInfo != nullptr && pInfo->_bHasSpeaker;
        if ( bHasSpeaker && inoutGraph._listSpeaker.empty() == false )
            node._speaker = inoutGraph._listSpeaker.front()._id;
        node._position._x = 200.0f + static_cast<float32>( ( node._id % 5 ) * 80 );
        node._position._y = 150.0f + static_cast<float32>( ( node._id % 5 ) * 60 );
        inoutGraph._listNode.push_back( std::move( node ) );
    }

    uint32 DialogueGraphEditModel::addSpeaker( DialogueGraphAsset& inoutGraph, string_view name )
    {
        const uint32 speakerID = inoutGraph.makeNextSpeakerID();
        inoutGraph._listSpeaker.push_back( DialogueSpeaker{ speakerID, string{ name } } );
        return speakerID;
    }

    void DialogueGraphEditModel::removeSpeaker( DialogueGraphAsset& inoutGraph, uint32 speakerID )
    {
        VectorUtil::removeIf( inoutGraph._listSpeaker, [speakerID]( const DialogueSpeaker& speaker )
        { return speaker._id == speakerID; } );
        for ( DialogueAssetNode& node : inoutGraph._listNode )
        {
            if ( node._speaker == speakerID )
                node._speaker = kDialogueNoSpeaker;
        }
    }

    void DialogueGraphEditModel::removeChoice( DialogueGraphAsset& inoutGraph, DialogueAssetNode& inoutNode, size_t choiceIndex )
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
        inoutNode._listChoice.erase( inoutNode._listChoice.begin() + static_cast<std::ptrdiff_t>( choiceIndex ) );
    }

    void DialogueGraphEditModel::commitNodeAdded( const DocumentEditRecorder& recorder )
    {
        recorder.notifyEdited( "Add Dialogue Node" );
    }

    void DialogueGraphEditModel::commitGraphReset( const DocumentEditRecorder& recorder )
    {
        recorder.notifyEdited( "Reset Dialogue Graph" );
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
        const uint32 speakerID = addSpeaker( inoutGraph, name );
        recorder.notifyEdited( "Add Dialogue Speaker" );
        return speakerID;
    }

    void DialogueGraphEditModel::removeSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 speakerID )
    {
        removeSpeaker( inoutGraph, speakerID );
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
        removeChoice( inoutGraph, inoutNode, choiceIndex );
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
