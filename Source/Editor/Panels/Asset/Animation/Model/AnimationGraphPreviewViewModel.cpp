#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationGraphPreviewViewModel.h"

#include "Editor/Common/Commands/Scene/EditorViewportPreview.h"

namespace sw::editor
{
    AnimationGraphPreviewViewModel::AnimationGraphPreviewViewModel()
        : _previewGraph{}
        , _previewPlayer{}
        , _previewStateName{}
        , _holdElapsed{}
        , _flowLinkID{ 0 }
        , _bPlaying{ SW_FALSE }
    {
    }

    void AnimationGraphPreviewViewModel::resetForDocument()
    {
        _previewPlayer.stop();
        _previewStateName.clear();
        _holdElapsed = Duration::zero();
        _flowLinkID  = 0;
        _bPlaying    = SW_FALSE;
    }

    void AnimationGraphPreviewViewModel::play( const AnimationGraphAsset& graph, string_view graphPath )
    {
        syncGraph( graph );
        (void)_previewPlayer.play( hashed_string{}, LoopMode::Once, Duration::zero() ); // 클립이 없어 재생은 비고 상태 이름만 옮긴다
        _bPlaying    = SW_TRUE;
        _holdElapsed = Duration::zero();
        EditorViewportPreview::applyAnimationNode( _previewPlayer.getCurrentStateName().c_str(), graphPath );
        recordTransition();
    }

    void AnimationGraphPreviewViewModel::advance( const AnimationGraphAsset& graph, string_view graphPath )
    {
        syncGraph( graph );
        step( graphPath );
    }

    void AnimationGraphPreviewViewModel::stop()
    {
        _previewPlayer.stop();
        _bPlaying = SW_FALSE;
    }

    void AnimationGraphPreviewViewModel::update( float32 deltaSeconds, string_view graphPath )
    {
        if ( _bPlaying == false )
            return;
        _holdElapsed += Duration::fromSeconds( deltaSeconds );
        if ( _holdElapsed < kHold )
            return;
        _holdElapsed = Duration::zero();
        step( graphPath );
    }

    bool AnimationGraphPreviewViewModel::isCurrentState( string_view nodeName ) const
    {
        const hashed_string& current = _previewPlayer.getCurrentStateName();
        return current.empty() == false && current.view() == nodeName;
    }

    uint32 AnimationGraphPreviewViewModel::takeFlowLinkID()
    {
        const uint32 linkID = _flowLinkID;
        _flowLinkID         = 0;
        return linkID;
    }

    void AnimationGraphPreviewViewModel::syncGraph( const AnimationGraphAsset& graph )
    {
        _previewGraph = graph;
        _previewPlayer.setGraph( &_previewGraph );
    }

    void AnimationGraphPreviewViewModel::step( string_view graphPath )
    {
        if ( _previewPlayer.advance() == false )
            _bPlaying = SW_FALSE;
        else
            EditorViewportPreview::applyAnimationNode( _previewPlayer.getCurrentStateName().c_str(), graphPath );
        recordTransition();
    }

    void AnimationGraphPreviewViewModel::recordTransition()
    {
        const string current{ _previewPlayer.getCurrentStateName().c_str() };
        if ( current != _previewStateName && _previewStateName.empty() == false )
        {
            // 노드 id 와 링크를 같은 사본에서 찾는다 — 예전에는 사본의 노드 id 로 문서의 링크를 찾아, 사본을 넣은 뒤 고친 문서에서는 다른 전이를 비출 수 있었다.
            const AnimationGraphNode* pFrom = _previewGraph.findNodeByName( _previewStateName );
            const AnimationGraphNode* pTo   = _previewGraph.findNodeByName( current );
            for ( const AnimationStateTransition& link : _previewGraph._listLink )
            {
                const bool bLinkBetweenNodes = pFrom != nullptr && pTo != nullptr && link._fromNode == pFrom->_id && link._toNode == pTo->_id;
                if ( bLinkBetweenNodes )
                    _flowLinkID = link._id;
            }
        }
        _previewStateName = current;
    }
} // namespace sw::editor
