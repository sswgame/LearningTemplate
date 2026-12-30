#include "pch.h"

#include "Editor/Panels/Asset/Audio/Model/AudioGraphViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Graph/AudioGraph.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"

namespace sw::editor
{
    namespace
    {
        constexpr Duration kAudioPreviewStopFade = Duration::fromSeconds( 0.05 ); ///< 미리듣기를 멈출 때의 페이드
    } // namespace

    AudioGraphViewModel::AudioGraphViewModel()
        : _editGraph{}
        , _nodeIDs{}
        , _listOrder{}
        , _previewID{ 0 }
        , _pPendingEditLabel{ nullptr }
        , _selectedNode{}
        , _pendingPlacedNode{ constant::InvalidIndex::kInt32 }
        , _placingNode{ constant::InvalidIndex::kInt32 }
        , _bOrderStale{ SW_TRUE }
        , _bOrderSorted{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool AudioGraphViewModel::refreshProcessingOrder()
    {
        if ( _bOrderStale == SW_TRUE )
        {
            _bOrderSorted = _editGraph.tryMakeProcessingOrder( _listOrder ) ? SW_TRUE : SW_FALSE; // 순서 구하기는 이름 찾기 · 위상 정렬이라 고친 뒤 한 번만 한다
            _bOrderStale  = SW_FALSE;
        }
        return _bOrderSorted == SW_TRUE;
    }

    void AudioGraphViewModel::clearNodeRefs()
    {
        _selectedNode.clear();
        _pendingPlacedNode = constant::InvalidIndex::kInt32;
        _placingNode       = constant::InvalidIndex::kInt32;
    }

    void AudioGraphViewModel::rebuildNodeIDs()
    {
        vector<string_view> listName;
        for ( const AudioGraphNodeDef& node : _editGraph._listNode )
        {
            listName.push_back( node._name.view() );
        }
        _nodeIDs.rebuild( listName );
    }

    expected<ReadResult, string> AudioGraphViewModel::readDocument( string_view path, AudioGraphDef& outStaged, string& /*outStatus*/ ) const
    {
        if ( outStaged.loadFromAsset( AssetID{ path } ) == false )
            return ReadResult::Invalid; // 읽기가 오류를 남긴다
        // 손으로 쓴 파일은 위치가 없어 처리 깊이로 한 번 놓는다. 놓기는 고침이 아니다(저장할 것이 생기지 않는다).
        (void)AudioGraphViewModel::layoutIfUnplaced( outStaged ); // 이미 놓인 파일이면 아무것도 하지 않는다
        return ReadResult::Read;
    }

    void AudioGraphViewModel::applyDocument( string_view /*path*/, AudioGraphDef&& staged, ReadResult /*result*/ ) noexcept
    {
        _editGraph   = std::move( staged );
        _bOrderStale = SW_TRUE;
        clearNodeRefs();
        _pPendingEditLabel = nullptr;
        _nodeIDs.reset();
        rebuildNodeIDs();
    }

    bool AudioGraphViewModel::applyText( string_view text )
    {
        AudioGraphDef restored;
        if ( restored.restoreFromSnapshotText( text, "<audio graph undo>" ) == false )
        {
            SW_LOG_ERROR_ID( "AudioGraphViewModel.AudioGraphUndoSnapshot", "Audio graph undo snapshot could not be read - the graph is kept as it was" );
            return false;
        }
        clearNodeRefs();
        restored._baseID = _editGraph._baseID; // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        _editGraph       = std::move( restored );
        _bOrderStale     = SW_TRUE;
        rebuildNodeIDs(); // 되돌린 뒤에도 남은 노드는 이름으로 옛 id 를 이어 받는다
        return true;
    }

    bool AudioGraphViewModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath ) const
    {
        return writer.save( diskPath, [this]( const AbsolutePath& writable )
        { return _editGraph.saveToAsset( writable ); } ) == AssetWriteResult::Written;
    }

    void AudioGraphViewModel::publishEdit()
    {
        if ( _pPendingEditLabel == nullptr )
            return;
        const utf8* const pLabel = _pPendingEditLabel;
        _pPendingEditLabel       = nullptr;
        getEditRecorder().notifyEdited( pLabel );
    }

    bool AudioGraphViewModel::isPreviewAudioReady()
    {
        return editor::EditorSubsystem::getSubsystem<AudioSubsystem>().isInitialized(); // 에디터는 오디오를 짓는 구성이라 서비스는 늘 있다(전용 서버 구성만 오디오를 짓지 않는다)
    }

    void AudioGraphViewModel::playPreview( const hashed_string& path )
    {
        if ( isPreviewAudioReady() == false )
            return;
        AudioEngine& engine = editor::EditorSubsystem::getSubsystem<AudioSubsystem>().getEngine();
        if ( _previewID.isValid() )
            engine.stop( _previewID, Duration::zero() );
        _previewID = engine.playClip( path, hashed_string( AudioMixerDef::kBusUI ), AudioEngine::ClipPlayParams{} );
    }

    void AudioGraphViewModel::stopPreview()
    {
        if ( _previewID.isValid() == false || isPreviewAudioReady() == false )
            return;
        editor::EditorSubsystem::getSubsystem<AudioSubsystem>().getEngine().stop( _previewID, kAudioPreviewStopFade );
        _previewID = SoundPlayingID{};
    }

    void AudioGraphViewModel::refreshPreview()
    {
        const bool bPreviewStarted = _previewID.isValid() && isPreviewAudioReady();
        if ( bPreviewStarted && editor::EditorSubsystem::getSubsystem<AudioSubsystem>().getEngine().isPlaying( _previewID ) == false )
            _previewID = SoundPlayingID{};
    }

    void AudioGraphViewModel::beginCanvasFrame()
    {
        _placingNode       = _pendingPlacedNode;
        _pendingPlacedNode = constant::InvalidIndex::kInt32;
    }

    bool AudioGraphViewModel::tryDecodePin( uint32 pinID, bool& outbInput ) const
    {
        uint32 nodeIndex = 0;
        return tryDecodePinID( pinID, nodeIndex, outbInput );
    }

    bool AudioGraphViewModel::connectPins( uint32 fromPin, uint32 toPin )
    {
        uint32     fromIndex = 0;
        uint32     toIndex   = 0;
        bool       bInput    = false;
        const bool bDecoded  = tryDecodePinID( fromPin, fromIndex, bInput ) && tryDecodePinID( toPin, toIndex, bInput );
        if ( bDecoded == false || AudioGraphViewModel::connect( _editGraph, fromIndex, toIndex ) == false )
            return false;
        recordEdit( "Connect Audio Graph Nodes" );
        return true;
    }

    bool AudioGraphViewModel::addNode( AudioGraphNodeType type, const float2& canvasPosition )
    {
        uint32 newIndex{ 0 };
        if ( AudioGraphViewModel::addNodeTo( _editGraph, type, canvasPosition, newIndex ) == false )
            return false;
        rebuildNodeIDs();
        _pendingPlacedNode = static_cast<int32>( newIndex );
        _selectedNode.select( static_cast<int32>( newIndex ) );
        recordEdit( "Add Audio Graph Node" );
        return true;
    }

    uint32 AudioGraphViewModel::duplicateNodes( const vector<hashed_string>& listName, const float2& offset )
    {
        const vector<hashed_string> listNew = AudioGraphViewModel::duplicateNodesIn( _editGraph, listName, offset );
        if ( listNew.empty() )
            return 0;
        rebuildNodeIDs();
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
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                outListName.push_back( _editGraph._listNode[*nodeIndex]._name );
        }
    }

    void AudioGraphViewModel::applyDeletions( vector<uint32>& inoutListLinkID, vector<uint32>& inoutListNodeID )
    {
        // 링크 id 는 받는 노드 id 와 입력 자리라, 큰 id 부터 지우면 같은 노드의 입력 자리가 뒤 자리부터 빠진다. 링크를 먼저 지운 뒤 노드를 지운다.
        VectorUtil::sort( inoutListLinkID, std::greater<uint32>{} );
        for ( const uint32 linkID : inoutListLinkID )
        {
            uint32 readerIndex = 0;
            uint32 inputSlot   = 0;
            if ( tryDecodeLinkID( linkID, readerIndex, inputSlot ) && AudioGraphViewModel::disconnect( _editGraph, readerIndex, inputSlot ) )
                recordEdit( "Delete Audio Graph Link" );
        }
        // 노드 id 는 번호 순이 아니다. 모두 번호로 푼 뒤 뒤 번호부터 지워야 앞 번호가 밀리지 않는다.
        vector<uint32> listNodeIndex;
        for ( const uint32 nodeID : inoutListNodeID )
        {
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                listNodeIndex.push_back( *nodeIndex );
        }
        VectorUtil::sort( listNodeIndex, std::greater<uint32>{} );
        bool bRemoved = false;
        for ( const uint32 nodeIndex : listNodeIndex )
        {
            bRemoved = AudioGraphViewModel::removeNode( _editGraph, nodeIndex ) || bRemoved;
        }
        if ( bRemoved == false )
            return;
        // 노드를 지우면 뒤 번호가 당겨진다. 번호로 든 고름 · 놓을 노드가 다른 노드를 가리키지 않게 푼다.
        recordEdit( "Delete Audio Graph Node" );
        clearNodeRefs();
        rebuildNodeIDs();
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
        const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
        if ( nodeIndex.has_value() )
            _selectedNode.select( static_cast<int32>( *nodeIndex ) );
    }

    AudioGraphNodeDef* AudioGraphViewModel::editSelectedNode()
    {
        return _selectedNode.isActiveInRange( _editGraph._listNode.size() ) ? &_editGraph._listNode[static_cast<size_t>( _selectedNode.get() )] : nullptr;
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
        _nodeIDs.rename( previousName.view(), pNode->_name.view() ); // 이름을 바꿔도 캔버스 id 는 그대로다
    }

    void AudioGraphViewModel::markCommentsEdited( EditorGraphCommentEdit edit )
    {
        static constexpr auto kArrLabel = EnumArray<EditorGraphCommentEdit, const utf8*>::makeKeyed( {
            {   EditorGraphCommentEdit::Add,    "Add Audio Graph Comment"},
            {EditorGraphCommentEdit::Rename, "Rename Audio Graph Comment"},
            {  EditorGraphCommentEdit::Move,   "Move Audio Graph Comment"},
            {EditorGraphCommentEdit::Delete, "Delete Audio Graph Comment"},
        } );
        recordEdit( kArrLabel[edit] );
    }

    bool AudioGraphViewModel::tryDecodePinID( uint32 pinID, uint32& outNodeIndex, bool& outbInput ) const
    {
        const uint32           slot      = pinID % kPinScale;
        const optional<uint32> nodeIndex = slot <= 1 ? findNodeIndexByID( pinID / kPinScale ) : nullopt;
        if ( nodeIndex.has_value() == false )
            return false;
        outNodeIndex = *nodeIndex;
        outbInput    = slot == 1;
        // 소스(오실레이터 · 잡음 · 그래뉼러)는 들어오는 핀을 그리지 않는다.
        return outbInput == false || AudioGraphRegistry::getNodeType( _editGraph._listNode[outNodeIndex]._type )._bSource == false;
    }

    bool AudioGraphViewModel::tryDecodeLinkID( uint32 linkID, uint32& outReaderIndex, uint32& outInputKey ) const
    {
        const optional<uint32> readerIndex = findNodeIndexByID( linkID / kLinkScale );
        if ( readerIndex.has_value() == false )
            return false;
        outReaderIndex = *readerIndex;
        outInputKey    = linkID % kLinkScale;
        return outInputKey < _editGraph._listNode[outReaderIndex]._listInput.size();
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
        if ( inoutDef.tryMakeProcessingOrder( listOrder ) )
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
        VectorUtil::removeAt( listInput, inputSlot );
        return true;
    }

    bool AudioGraphViewModel::addNodeTo( AudioGraphDef& inoutDef, AudioGraphNodeType type, const float2& canvasPosition, uint32& outNodeIndex )
    {
        if ( inoutDef._listNode.size() >= AudioGraphDef::kMaxNodeCount )
            return false;
        AudioGraphNodeDef node;
        node._name           = EditorNaming::makeUniqueInterned( AudioGraphRegistry::getNodeType( type )._pName, "", [&inoutDef]( const hashed_string& name )
        { return inoutDef.findNodeIndex( name ).has_value(); } );
        node._type           = type;
        node._editorPosition = canvasPosition;
        outNodeIndex         = static_cast<uint32>( inoutDef._listNode.size() );
        inoutDef._listNode.push_back( std::move( node ) );
        return true;
    }

    vector<hashed_string> AudioGraphViewModel::duplicateNodesIn( AudioGraphDef& inoutDef, const vector<hashed_string>& listName, const float2& offset )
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
            if ( addNodeTo( inoutDef, source._type, source._editorPosition + offset, newIndex ) == false )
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

    string AudioGraphViewModel::writeNodeNames( const vector<hashed_string>& listName )
    {
        StringBuilder<constant::buffer::kMax256> text;
        for ( const hashed_string& name : listName )
        {
            text.appendFormat( "%#:%#", name.view().size(), name.view() );
        }
        return text.toString();
    }

    bool AudioGraphViewModel::readNodeNames( string_view text, vector<hashed_string>& outListName )
    {
        outListName.clear();
        string_view remaining = text;
        while ( remaining.empty() == false )
        {
            uint64      length = 0;
            string_view afterLength;
            const bool  bHeader = StringUtil::parseDecimalPrefix( remaining, length, afterLength, remaining.size() ) && afterLength.empty() == false && afterLength.front() == ':';
            if ( bHeader == false || length > afterLength.size() - 1 )
            {
                outListName.clear();
                return false;
            }
            outListName.push_back( hashed_string( afterLength.substr( 1, static_cast<size_t>( length ) ) ) );
            remaining = afterLength.substr( 1 + static_cast<size_t>( length ) );
        }
        return true;
    }

    bool AudioGraphViewModel::removeNode( AudioGraphDef& inoutDef, uint32 nodeIndex )
    {
        if ( nodeIndex >= inoutDef._listNode.size() )
            return false;
        const hashed_string name = inoutDef._listNode[nodeIndex]._name;
        VectorUtil::removeAt( inoutDef._listNode, nodeIndex );
        for ( AudioGraphNodeDef& node : inoutDef._listNode )
        {
            (void)VectorUtil::removeValue( node._listInput, name );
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
        if ( inoutDef._listNode.empty() || inoutDef.tryMakeProcessingOrder( listOrder ) == false )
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
        // 배치가 그래프만으로 정해지므로 모두 원점으로 남는 그래프(노드 하나)는 다음에 다시 놓여도 같은 자리다. 첫 노드를 띄우는 표시는 두지 않는다.
        return true;
    }
} // namespace sw::editor
