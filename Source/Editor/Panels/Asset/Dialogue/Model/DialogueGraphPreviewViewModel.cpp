#include "pch.h"

#include "Editor/Panels/Asset/Dialogue/Model/DialogueGraphPreviewViewModel.h"

#include "Editor/Common/Commands/Scene/EditorViewportPreview.h"

#include "Engine/Gameplay/Dialogue/DialogueCursor.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"

namespace sw::editor
{
    DialogueGraphPreviewViewModel::DialogueGraphPreviewViewModel()
        : _holdElapsed{}
        , _nodeID{ 0 }
        , _bPlaying{ SW_FALSE }
    {
    }

    void DialogueGraphPreviewViewModel::play( const DialogueGraphAsset& graph, string_view graphPath )
    {
        const DialogueAssetNode* pStart = graph.findStartNode();
        _bPlaying                       = SW_TRUE;
        enterNode( graph, graphPath, pStart != nullptr ? optional<uint32>( pStart->_id ) : nullopt );
    }

    void DialogueGraphPreviewViewModel::step( const DialogueGraphAsset& graph, string_view graphPath, const DialogueStepInput& input )
    {
        if ( _nodeID <= 0 )
        {
            const DialogueAssetNode* pStart = graph.findStartNode();
            enterNode( graph, graphPath, pStart != nullptr ? optional<uint32>( pStart->_id ) : nullopt );
            return;
        }
        const DialogueAssetNode* pNode = graph.findNode( _nodeID );
        enterNode( graph, graphPath, pNode != nullptr ? DialogueCursor::step( graph, *pNode, input ) : nullopt );
    }

    void DialogueGraphPreviewViewModel::stop()
    {
        _bPlaying    = SW_FALSE;
        _nodeID      = 0;
        _holdElapsed = Duration::zero();
    }

    void DialogueGraphPreviewViewModel::update( const DialogueGraphAsset& graph, string_view graphPath, float32 deltaSeconds )
    {
        if ( _bPlaying == false || _nodeID <= 0 )
            return;
        const DialogueAssetNode* pNode = graph.findNode( _nodeID );
        const DialogueNodeInfo*  pInfo = pNode != nullptr ? DialogueGraphAsset::findNodeInfo( pNode->_type ) : nullptr;
        if ( pInfo == nullptr )
        {
            _bPlaying = SW_FALSE;
            return;
        }

        switch ( pInfo->_flow )
        {
            case DialogueNodeFlow::PassThrough:
            {
                step( graph, graphPath, DialogueStepInput{} );
                return;
            }
            case DialogueNodeFlow::WaitAdvance:
            {
                _holdElapsed += Duration::fromSeconds( deltaSeconds );
                if ( _holdElapsed < kHold )
                    return;
                step( graph, graphPath, DialogueStepInput{} );
                return;
            }
            case DialogueNodeFlow::Finish:
            {
                _bPlaying = SW_FALSE;
                return;
            }
            case DialogueNodeFlow::WaitChoice: // 사람이 툴바 버튼으로 선택한다
            case DialogueNodeFlow::Condition:
            {
                return;
            }
        }
    }

    void DialogueGraphPreviewViewModel::enterNode( const DialogueGraphAsset& graph, string_view graphPath, optional<uint32> nextNodeID )
    {
        _holdElapsed                   = Duration::zero();
        const DialogueAssetNode* pNode = nextNodeID.has_value() ? graph.findNode( *nextNodeID ) : nullptr;
        const DialogueNodeInfo*  pInfo = pNode != nullptr ? DialogueGraphAsset::findNodeInfo( pNode->_type ) : nullptr;
        if ( pInfo == nullptr )
        {
            _bPlaying = SW_FALSE;
            return;
        }

        _nodeID = *nextNodeID;
        // 러너가 알리는 노드(대사, 선택지)만 뷰포트에 보인다.
        if ( pInfo->_flow == DialogueNodeFlow::WaitAdvance || pInfo->_flow == DialogueNodeFlow::WaitChoice )
            EditorViewportPreview::applyDialogueLine( graphPath, pNode->_speaker, pNode->_text );
        if ( pInfo->_flow == DialogueNodeFlow::Finish )
            _bPlaying = SW_FALSE;
    }
} // namespace sw::editor
