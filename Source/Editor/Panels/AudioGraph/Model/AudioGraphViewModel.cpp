#include "pch.h"

#include "Editor/Panels/AudioGraph/Model/AudioGraphViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Graph/AudioGraph.h"

namespace sw::editor
{
    AudioGraphViewModel::AudioGraphViewModel()
        : _editGraph{}
        , _listOrder{}
        , _previewID{ 0 }
        , _pendingEdit{}
        , _selectedNode{}
        , _pendingPlacedNode{ constant::invalid_index::kInt32 }
        , _placingNode{ constant::invalid_index::kInt32 }
    {
    }

    void AudioGraphViewModel::clearNodeRefs()
    {
        _selectedNode.clear();
        _pendingPlacedNode = constant::invalid_index::kInt32;
        _placingNode       = constant::invalid_index::kInt32;
    }

    ToolAssetLoadResult AudioGraphViewModel::readDocument( string_view path, AudioGraphDef& outStaged, string& /*outStatus*/ ) const
    {
        if ( outStaged.loadFromAsset( AssetID{ path } ) == false )
            return ToolAssetLoadResult::Malformed; // 읽기가 오류를 남긴다
        // 손으로 쓴 파일은 위치가 없어 처리 깊이로 한 번 놓는다. 놓기는 고침이 아니다(저장할 것이 생기지 않는다).
        (void)AudioGraphViewModel::layoutIfUnplaced( outStaged ); // 이미 놓인 파일이면 아무것도 하지 않는다
        return ToolAssetLoadResult::Loaded;
    }

    void AudioGraphViewModel::applyDocument( string_view /*path*/, AudioGraphDef&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _editGraph = std::move( staged );
        clearNodeRefs();
        _pendingEdit = AudioGraphEdit{};
    }

    void AudioGraphViewModel::restore( string_view xmlText )
    {
        clearNodeRefs();
        AudioGraphDef restored;
        if ( restored.loadFromDetachedText( xmlText, "<audio graph undo>" ) == false )
            SW_LOG_ERROR_ID( "AudioGraphViewModel.AudioGraphUndoSnapshot", "Audio graph undo snapshot could not be read - the graph is cleared" );
        restored._baseID = _editGraph._baseID; // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        _editGraph       = std::move( restored );
    }

    bool AudioGraphViewModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath ) const
    {
        return writer.save( diskPath, [this]( const AbsolutePath& writable )
        { return _editGraph.saveToAsset( writable ); } ) == AssetWriteResult::Written;
    }

    void AudioGraphViewModel::publishEdit()
    {
        if ( _pendingEdit._pLabel == nullptr )
            return;
        const utf8* const pLabel = _pendingEdit._pLabel;
        _pendingEdit             = AudioGraphEdit{};
        getEditRecorder().notifyEdited( pLabel );
    }

    bool AudioGraphViewModel::isPreviewAudioReady()
    {
        return editor::getSubsystem<AudioSubsystem>().isInitialized(); // 에디터는 오디오를 짓는 구성이라 서비스는 늘 있다(전용 서버 구성만 오디오를 짓지 않는다)
    }

    void AudioGraphViewModel::playPreview( const hashed_string& path )
    {
        if ( isPreviewAudioReady() == false )
            return;
        AudioEngine& engine = editor::getSubsystem<AudioSubsystem>().getEngine();
        if ( _previewID.isValid() )
            engine.stop( _previewID, Duration::zero() );
        _previewID = engine.playClip( path, hashed_string( AudioMixerDef::kBusUI ), AudioClipPlayParams{} );
    }

    void AudioGraphViewModel::stopPreview()
    {
        if ( _previewID.isValid() == false || isPreviewAudioReady() == false )
            return;
        editor::getSubsystem<AudioSubsystem>().getEngine().stop( _previewID, Duration::fromSeconds( 0.05 ) );
        _previewID = AudioPlayingID{};
    }

    void AudioGraphViewModel::refreshPreview()
    {
        if ( _previewID.isValid() && isPreviewAudioReady() && editor::getSubsystem<AudioSubsystem>().getEngine().isPlaying( _previewID ) == false )
            _previewID = AudioPlayingID{};
    }

    void AudioGraphViewModel::beginCanvasFrame()
    {
        _placingNode       = _pendingPlacedNode;
        _pendingPlacedNode = constant::invalid_index::kInt32;
    }

    bool AudioGraphViewModel::tryDecodePin( uint32 pinID, bool& outbInput ) const
    {
        uint32 nodeIndex = 0;
        return AudioGraphViewModel::tryDecodePinID( _editGraph, pinID, nodeIndex, outbInput );
    }

    bool AudioGraphViewModel::connectPins( uint32 fromPin, uint32 toPin )
    {
        uint32     fromIndex = 0;
        uint32     toIndex   = 0;
        bool       bInput    = false;
        const bool bDecoded  = AudioGraphViewModel::tryDecodePinID( _editGraph, fromPin, fromIndex, bInput ) && AudioGraphViewModel::tryDecodePinID( _editGraph, toPin, toIndex, bInput );
        if ( bDecoded == false || AudioGraphViewModel::connect( _editGraph, fromIndex, toIndex ) == false )
            return false;
        recordEdit( "Connect Audio Graph Nodes" );
        return true;
    }

    bool AudioGraphViewModel::addNode( AudioGraphNodeKind type, const float2& canvasPosition )
    {
        uint32 newIndex{ 0 };
        if ( AudioGraphViewModel::addNode( _editGraph, type, canvasPosition, newIndex ) == false )
            return false;
        _pendingPlacedNode = static_cast<int32>( newIndex );
        _selectedNode.select( static_cast<int32>( newIndex ) );
        recordEdit( "Add Audio Graph Node" );
        return true;
    }

    uint32 AudioGraphViewModel::duplicateNodes( const vector<hashed_string>& listName, const float2& offset )
    {
        const vector<hashed_string> listNew = AudioGraphViewModel::duplicateNodes( _editGraph, listName, offset );
        if ( listNew.empty() )
            return 0;
        // 방금 붙인 사본이라 늘 있다.
        _selectedNode.select( static_cast<int32>( _editGraph.findNodeIndex( listNew.back() ).value() ) );
        _pendingPlacedNode = static_cast<int32>( _editGraph.findNodeIndex( listNew.front() ).value() ); // 사본은 뒤에 붙는다 — 다음 캔버스 프레임이 첫 사본부터 데이터 자리에 놓는다
        recordEdit( "Duplicate Audio Graph Nodes" );
        return static_cast<uint32>( listNew.size() );
    }

    void AudioGraphViewModel::collectNodeNames( const vector<uint32>& listNodeID, vector<hashed_string>& outListName ) const
    {
        outListName.clear();
        for ( const uint32 nodeID : listNodeID )
        {
            uint32 nodeIndex = 0;
            if ( AudioGraphViewModel::tryDecodeNodeID( _editGraph, nodeID, nodeIndex ) )
                outListName.push_back( _editGraph._listNode[nodeIndex]._name );
        }
    }

    void AudioGraphViewModel::applyDeletions( vector<uint32>& inoutListLinkID, vector<uint32>& inoutListNodeID )
    {
        // 번호가 밀리지 않게 큰 id 부터 지운다(같은 노드의 입력 자리도 뒤 자리가 큰 id 다). 링크를 먼저 지운 뒤 노드를 지운다.
        VectorUtil::sort( inoutListLinkID, std::greater<uint32>{} );
        for ( const uint32 linkID : inoutListLinkID )
        {
            uint32 readerIndex = 0;
            uint32 inputSlot   = 0;
            if ( AudioGraphViewModel::tryDecodeLinkID( _editGraph, linkID, readerIndex, inputSlot ) && AudioGraphViewModel::disconnect( _editGraph, readerIndex, inputSlot ) )
                recordEdit( "Delete Audio Graph Link" );
        }
        VectorUtil::sort( inoutListNodeID, std::greater<uint32>{} );
        for ( const uint32 nodeID : inoutListNodeID )
        {
            uint32 nodeIndex = 0;
            if ( AudioGraphViewModel::tryDecodeNodeID( _editGraph, nodeID, nodeIndex ) && AudioGraphViewModel::removeNode( _editGraph, nodeIndex ) )
            {
                // 노드를 지우면 뒤 번호가 당겨진다 — 번호로 든 고름 · 놓을 노드가 다른 노드를 가리키지 않게 푼다.
                recordEdit( "Delete Audio Graph Node" );
                clearNodeRefs();
            }
        }
    }

    void AudioGraphViewModel::recordNodePosition( uint32 nodeIndex, const float2& position )
    {
        if ( nodeIndex >= _editGraph._listNode.size() || isPlacingNode( nodeIndex ) )
            return;
        float2&    stored = _editGraph._listNode[nodeIndex]._editorPosition;
        const bool bMoved = MathUtil::abs( position._x - stored._x ) > kMoveEpsilon || MathUtil::abs( position._y - stored._y ) > kMoveEpsilon;
        if ( bMoved == false )
            return;
        stored = position;
        recordEdit( "Move Audio Graph Nodes" );
    }

    void AudioGraphViewModel::selectNodeByID( uint32 nodeID )
    {
        uint32 nodeIndex = 0;
        if ( AudioGraphViewModel::tryDecodeNodeID( _editGraph, nodeID, nodeIndex ) )
            _selectedNode.select( static_cast<int32>( nodeIndex ) );
    }

    AudioGraphNodeDef* AudioGraphViewModel::editSelectedNode()
    {
        return _selectedNode.isIn( _editGraph._listNode.size() ) ? &_editGraph._listNode[static_cast<size_t>( _selectedNode.get() )] : nullptr;
    }

    void AudioGraphViewModel::setSelectedAsOutput()
    {
        const AudioGraphNodeDef* pNode = editSelectedNode();
        if ( pNode == nullptr )
            return;
        _editGraph._output = pNode->_name;
        recordEdit( "Set Audio Graph Output" );
    }

    void AudioGraphViewModel::followSelectedRename( const hashed_string& previousName )
    {
        const AudioGraphNodeDef* pNode = editSelectedNode();
        if ( pNode == nullptr || pNode->_name.isEqual( previousName, TextCase::Exact ) )
            return;
        AudioGraphViewModel::replaceNodeReferences( _editGraph, previousName, pNode->_name );
    }

    const DocumentEditRecorder& AudioGraphViewModel::getEditRecorder() const
    {
        SW_ASSERT( _pEditRecorder != nullptr ); // 문서 패널이 만들 때 건다(`registerDocumentEditRecorder`)
        return *_pEditRecorder;
    }

    void AudioGraphViewModel::markCommentsEdited( EditorGraphCommentEdit edit )
    {
        static constexpr const utf8* kArrLabel[] = { "Add Audio Graph Comment", "Rename Audio Graph Comment", "Move Audio Graph Comment", "Delete Audio Graph Comment" };
        recordEdit( kArrLabel[static_cast<uint32>( edit )] );
    }

    bool AudioGraphViewModel::tryDecodeNodeID( const AudioGraphDef& def, uint32 nodeID, uint32& outNodeIndex )
    {
        const bool bInRange = 1 <= nodeID && nodeID <= static_cast<uint32>( def._listNode.size() );
        if ( bInRange == false )
            return false;
        outNodeIndex = static_cast<uint32>( nodeID - 1 );
        return true;
    }

    bool AudioGraphViewModel::tryDecodePinID( const AudioGraphDef& def, uint32 pinID, uint32& outNodeIndex, bool& outbInput )
    {
        const uint32 slot       = pinID % kPinScale;
        const bool   bKnownSlot = pinID > 0 && slot <= 1;
        if ( bKnownSlot == false || tryDecodeNodeID( def, pinID / kPinScale, outNodeIndex ) == false )
            return false;
        outbInput = slot == 1;
        // 소스(오실레이터 · 잡음 · 그래뉼러)는 들어오는 핀을 그리지 않는다.
        return outbInput == false || AudioGraphRegistry::getNodeType( def._listNode[outNodeIndex]._type )._bSource == false;
    }

    bool AudioGraphViewModel::tryDecodeLinkID( const AudioGraphDef& def, uint32 linkID, uint32& outReaderIndex, uint32& outInputSlot )
    {
        if ( linkID <= 0 || tryDecodeNodeID( def, linkID / kLinkScale, outReaderIndex ) == false )
            return false;
        outInputSlot = static_cast<uint32>( linkID % kLinkScale );
        return outInputSlot < def._listNode[outReaderIndex]._listInput.size();
    }

    bool AudioGraphViewModel::connect( AudioGraphDef& inoutDef, uint32 fromIndex, uint32 toIndex )
    {
        const size_t nodeCount  = inoutDef._listNode.size();
        const bool   bValidEnds = fromIndex < nodeCount && toIndex < nodeCount;
        if ( bValidEnds == false || fromIndex == toIndex )
            return false;
        AudioGraphNodeDef& reader = inoutDef._listNode[toIndex];
        if ( AudioGraphRegistry::getNodeType( reader._type )._bSource )
            return false;
        const hashed_string& name = inoutDef._listNode[fromIndex]._name;
        for ( const hashed_string& input : reader._listInput )
        {
            if ( input == name )
                return false;
        }
        reader._listInput.push_back( name );
        vector<uint32> listOrder;
        if ( inoutDef.makeProcessingOrder( listOrder ) )
            return true;
        reader._listInput.pop_back(); // 고리 — 잇기 전으로 되돌린다
        return false;
    }

    bool AudioGraphViewModel::disconnect( AudioGraphDef& inoutDef, uint32 readerIndex, uint32 inputSlot )
    {
        if ( readerIndex >= inoutDef._listNode.size() )
            return false;
        vector<hashed_string>& listInput = inoutDef._listNode[readerIndex]._listInput;
        if ( inputSlot >= listInput.size() )
            return false;
        listInput.erase( listInput.begin() + static_cast<ptrdiff_t>( inputSlot ) );
        return true;
    }

    bool AudioGraphViewModel::addNode( AudioGraphDef& inoutDef, AudioGraphNodeKind type, const float2& canvasPosition, uint32& outNodeIndex )
    {
        if ( inoutDef._listNode.size() >= AudioGraphDef::kMaxNodeCount )
            return false;
        const utf8* pTypeName = AudioGraphRegistry::getNodeType( type )._pName;
        uint32      number    = 1;
        string      name      = pTypeName;
        while ( inoutDef.findNodeIndex( hashed_string( string_view( name ) ) ).has_value() )
        {
            ++number;
            StringBuilder<constant::buffer::kMax64> numbered;
            numbered.append( pTypeName ).append( number );
            name = string( numbered.view() );
        }
        AudioGraphNodeDef node;
        node._name           = hashed_string( string_view( name ) );
        node._type           = type;
        node._editorPosition = canvasPosition;
        outNodeIndex         = static_cast<uint32>( inoutDef._listNode.size() );
        inoutDef._listNode.push_back( std::move( node ) );
        return true;
    }

    vector<hashed_string> AudioGraphViewModel::duplicateNodes( AudioGraphDef& inoutDef, const vector<hashed_string>& listName, const float2& offset )
    {
        vector<hashed_string> listSource;
        vector<hashed_string> listNew;
        for ( const hashed_string& name : listName )
        {
            const optional<uint32> sourceIndex = inoutDef.findNodeIndex( name );
            uint32                 newIndex    = 0;
            if ( sourceIndex.has_value() == false )
                continue;                                                      // 고른 뒤 지운 노드
            const AudioGraphNodeDef source = inoutDef._listNode[*sourceIndex]; // addNode 가 목록을 늘리기 전에 값으로 둔다
            if ( addNode( inoutDef, source._type, source._editorPosition + offset, newIndex ) == false )
                break; // 노드 수 상한
            AudioGraphNodeDef& copy = inoutDef._listNode[newIndex];
            copy._listParameter     = source._listParameter;
            copy._clip              = source._clip;
            listSource.push_back( name );
            listNew.push_back( copy._name );
        }
        for ( size_t index = 0; index < listSource.size(); ++index )
        {
            // 위 반복이 둘 다 찾았거나 만든 이름이다.
            const AudioGraphNodeDef source = inoutDef._listNode[inoutDef.findNodeIndex( listSource[index] ).value()];
            AudioGraphNodeDef&      copy   = inoutDef._listNode[inoutDef.findNodeIndex( listNew[index] ).value()];
            for ( const hashed_string& input : source._listInput )
            {
                for ( size_t mapIndex = 0; mapIndex < listSource.size(); ++mapIndex )
                {
                    if ( listSource[mapIndex] == input )
                        copy._listInput.push_back( listNew[mapIndex] );
                }
            }
        }
        return listNew;
    }

    bool AudioGraphViewModel::removeNode( AudioGraphDef& inoutDef, uint32 nodeIndex )
    {
        if ( nodeIndex >= inoutDef._listNode.size() )
            return false;
        const hashed_string name = inoutDef._listNode[nodeIndex]._name;
        inoutDef._listNode.erase( inoutDef._listNode.begin() + static_cast<ptrdiff_t>( nodeIndex ) );
        for ( AudioGraphNodeDef& node : inoutDef._listNode )
        {
            for ( size_t inputIndex = node._listInput.size(); inputIndex > 0; --inputIndex )
            {
                if ( node._listInput[inputIndex - 1] == name )
                    node._listInput.erase( node._listInput.begin() + static_cast<ptrdiff_t>( inputIndex - 1 ) );
            }
        }
        if ( inoutDef._output == name )
            inoutDef._output = hashed_string{};
        return true;
    }

    void AudioGraphViewModel::replaceNodeReferences( AudioGraphDef& inoutDef, const hashed_string& oldName, const hashed_string& newName )
    {
        for ( AudioGraphNodeDef& node : inoutDef._listNode )
        {
            for ( hashed_string& input : node._listInput )
            {
                if ( input.isEqual( oldName, TextCase::Exact ) )
                    input = newName;
            }
        }
        if ( inoutDef._output.isEqual( oldName, TextCase::Exact ) )
            inoutDef._output = newName;
    }

    bool AudioGraphViewModel::layoutIfUnplaced( AudioGraphDef& inoutDef )
    {
        for ( const AudioGraphNodeDef& node : inoutDef._listNode )
        {
            const bool bPlaced = node._editorPosition._x != 0.0f || node._editorPosition._y != 0.0f;
            if ( bPlaced )
                return false;
        }
        vector<uint32> listOrder;
        if ( inoutDef._listNode.empty() || inoutDef.makeProcessingOrder( listOrder ) == false )
            return false;
        // 깊이 = 가장 깊은 입력 + 1(처리 순서대로 구하므로 입력이 먼저 정해진다).
        vector<uint32> listDepth( inoutDef._listNode.size(), 0 );
        vector<uint32> listRowCount( inoutDef._listNode.size() + 1, 0 );
        for ( const uint32 nodeIndex : listOrder )
        {
            AudioGraphNodeDef& node  = inoutDef._listNode[nodeIndex];
            uint32             depth = 0;
            for ( const hashed_string& input : node._listInput )
            {
                depth = MathUtil::max( depth, listDepth[inoutDef.findNodeIndex( input ).value()] + 1u ); // 처리 순서를 만든 그래프라 입력은 모두 있다
            }
            listDepth[nodeIndex] = depth;
            const uint32 row     = listRowCount[depth]++;
            node._editorPosition = float2{ static_cast<float32>( depth ) * kLayoutColumnWidth, static_cast<float32>( row ) * kLayoutRowHeight };
        }
        // 모두 원점이면 다음에 다시 놓이므로 첫 노드를 한 칸 띄운다(원점 하나가 "놓지 않음" 으로 읽히지 않게).
        inoutDef._listNode[listOrder.front()]._editorPosition._y += 1.0f;
        return true;
    }
} // namespace sw::editor
