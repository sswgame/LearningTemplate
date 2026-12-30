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
        : _listOrder{}
        , _previewID{ 0 }
        , _bOrderStale{ SW_TRUE }
        , _bOrderSorted{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool AudioGraphViewModel::refreshProcessingOrder()
    {
        if ( _bOrderStale == SW_TRUE )
        {
            _bOrderSorted = _graph.tryMakeProcessingOrder( _listOrder ) ? SW_TRUE : SW_FALSE; // 순서 구하기는 이름 찾기 · 위상 정렬이라 고친 뒤 한 번만 한다
            _bOrderStale  = SW_FALSE;
        }
        return _bOrderSorted == SW_TRUE;
    }

    const EditorGraphEditLabels& AudioGraphViewModel::getEditLabels() const
    {
        static constexpr EditorGraphEditLabels kLabels{
            "Move Audio Graph Nodes", "Paste Audio Graph Nodes", "Duplicate Audio Graph Nodes", "Delete Audio Graph Node", "Delete Audio Graph Link",
            EnumArray<EditorGraphCommentEdit, const utf8*>::makeKeyed( {
                                                                        { EditorGraphCommentEdit::Add, "Add Audio Graph Comment" },
                                                                        { EditorGraphCommentEdit::Rename, "Rename Audio Graph Comment" },
                                                                        { EditorGraphCommentEdit::Move, "Move Audio Graph Comment" },
                                                                        { EditorGraphCommentEdit::Delete, "Delete Audio Graph Comment" },
                                                                        }
               )
        };
        return kLabels;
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
        _graph       = std::move( staged );
        _bOrderStale = SW_TRUE;
        _editState.reset();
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
        restored._baseID = _graph._baseID; // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        _graph           = std::move( restored );
        _bOrderStale     = SW_TRUE;
        _editState.clearPlacement();
        rebuildNodeIDs(); // 되돌린 뒤에도 남은 노드는 이름으로 옛 id 를 이어 받는다
        dropRemovedSelection();
        return true;
    }

    bool AudioGraphViewModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath ) const
    {
        return writer.save( diskPath, [this]( const AbsolutePath& writable )
        { return _graph.saveToAsset( writable ); } ) == AssetWriteResult::Written;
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
        if ( bDecoded == false || AudioGraphViewModel::connect( _graph, fromIndex, toIndex ) == false )
            return false;
        recordEdit( "Connect Audio Graph Nodes" );
        return true;
    }

    bool AudioGraphViewModel::addNode( AudioGraphNodeType type, const float2& canvasPosition )
    {
        uint32 newIndex{ 0 };
        if ( AudioGraphViewModel::addNodeTo( _graph, type, canvasPosition, newIndex ) == false )
            return false;
        rebuildNodeIDs();
        _editState.placeOnNextFrame( makeNodeID( newIndex ) );
        recordEdit( "Add Audio Graph Node" );
        return true;
    }

    optional<AudioGraphViewModel::Fragment> AudioGraphViewModel::copyFragment( vector<uint32>& inoutListNodeID ) const
    {
        optional<Fragment> listName{ Fragment{} };
        for ( const uint32 nodeID : inoutListNodeID )
        {
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                listName->push_back( _graph._listNode[*nodeIndex]._name );
        }
        if ( listName->empty() )
            listName.reset();
        return listName;
    }

    optional<AudioGraphViewModel::Fragment> AudioGraphViewModel::readFragment( string_view text ) const
    {
        optional<Fragment> listName = readNodeNames( text );
        if ( listName.has_value() )
        {
            VectorUtil::removeIf( *listName, [this]( const hashed_string& name )
            { return _graph.findNodeIndex( name ).has_value() == false; } );
        }
        return listName;
    }

    vector<float2> AudioGraphViewModel::collectFragmentPositions( const Fragment& fragment ) const
    {
        vector<float2> listPosition;
        for ( const hashed_string& name : fragment )
        {
            listPosition.push_back( getNodePosition( _graph.findNodeIndex( name ).value() ) ); // readFragment · copyFragment 가 남은 노드만 담았다
        }
        return listPosition;
    }

    void AudioGraphViewModel::insertFragment( const Fragment& fragment, EditorGraphEditCommand command, const float2& offset )
    {
        const vector<hashed_string> listNew = AudioGraphViewModel::duplicateNodesIn( _graph, fragment, offset );
        if ( listNew.empty() )
            return;
        rebuildNodeIDs();
        for ( const hashed_string& name : listNew )
        {
            _editState.placeOnNextFrame( makeNodeID( _graph.findNodeIndex( name ).value() ) ); // 방금 붙인 사본이라 늘 있다
        }
        recordEdit( command == EditorGraphEditCommand::Duplicate ? getEditLabels()._pDuplicateNode : getEditLabels()._pPasteNode );
    }

    void AudioGraphViewModel::applyRemovals( const vector<uint32>& listLinkID, const vector<uint32>& listNodeID )
    {
        // 링크 id 는 받는 노드 id 와 입력 자리라, 큰 id 부터 지우면 같은 노드의 입력 자리가 뒤 자리부터 빠진다. 링크를 먼저 지운 뒤 노드를 지운다.
        vector<uint32> listSortedLinkID = listLinkID;
        VectorUtil::sort( listSortedLinkID, std::greater<uint32>{} );
        for ( const uint32 linkID : listSortedLinkID )
        {
            uint32 readerIndex = 0;
            uint32 inputSlot   = 0;
            if ( tryDecodeLinkID( linkID, readerIndex, inputSlot ) && AudioGraphViewModel::disconnect( _graph, readerIndex, inputSlot ) )
                recordEdit( getEditLabels()._pDeleteLink );
        }
        // 노드 id 는 번호 순이 아니다. 모두 번호로 푼 뒤 뒤 번호부터 지워야 앞 번호가 밀리지 않는다.
        vector<uint32> listNodeIndex;
        for ( const uint32 nodeID : listNodeID )
        {
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                listNodeIndex.push_back( *nodeIndex );
        }
        VectorUtil::sort( listNodeIndex, std::greater<uint32>{} );
        bool bRemoved = false;
        for ( const uint32 nodeIndex : listNodeIndex )
        {
            bRemoved = AudioGraphViewModel::removeNode( _graph, nodeIndex ) || bRemoved;
        }
        if ( bRemoved == false )
            return;
        rebuildNodeIDs();
        dropRemovedSelection();
        recordEdit( getEditLabels()._pDeleteNode );
    }

    AudioGraphNodeDef* AudioGraphViewModel::editSelectedNode()
    {
        const optional<uint32> nodeIndex = findSelectedNodeIndex();
        return nodeIndex.has_value() ? &_graph._listNode[*nodeIndex] : nullptr;
    }

    void AudioGraphViewModel::setSelectedAsOutput()
    {
        const AudioGraphNodeDef* pNode = editSelectedNode();
        if ( pNode == nullptr )
            return;
        _graph._output = pNode->_name;
        recordEdit( "Set Audio Graph Output" );
    }

    void AudioGraphViewModel::followSelectedRename( const hashed_string& previousName )
    {
        const AudioGraphNodeDef* pNode = editSelectedNode();
        if ( pNode == nullptr || pNode->_name.isEqual( previousName, TextCase::Exact ) )
            return;
        AudioGraphViewModel::replaceNodeReferences( _graph, previousName, pNode->_name );
        _editState.editNodeIDs().rename( previousName.view(), pNode->_name.view() ); // 이름을 바꿔도 캔버스 id 는 그대로다
    }

    bool AudioGraphViewModel::tryDecodePinID( uint32 pinID, uint32& outNodeIndex, bool& outbInput ) const
    {
        const uint32           slot      = kPinCode.decodeSlot( pinID );
        const optional<uint32> nodeIndex = slot <= kInputPinSlot ? findNodeIndexByID( kPinCode.decodeNodeID( pinID ) ) : nullopt;
        if ( nodeIndex.has_value() == false )
            return false;
        outNodeIndex = *nodeIndex;
        outbInput    = slot == kInputPinSlot;
        // 소스(오실레이터 · 잡음 · 그래뉼러)는 들어오는 핀을 그리지 않는다.
        return outbInput == false || AudioGraphRegistry::getNodeType( _graph._listNode[outNodeIndex]._type )._bSource == false;
    }

    bool AudioGraphViewModel::tryDecodeLinkID( uint32 linkID, uint32& outReaderIndex, uint32& outInputKey ) const
    {
        const optional<uint32> readerIndex = findNodeIndexByID( kLinkCode.decodeNodeID( linkID ) );
        if ( readerIndex.has_value() == false )
            return false;
        outReaderIndex = *readerIndex;
        outInputKey    = kLinkCode.decodeSlot( linkID );
        return outInputKey < _graph._listNode[outReaderIndex]._listInput.size();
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

    optional<vector<hashed_string>> AudioGraphViewModel::readNodeNames( string_view text )
    {
        optional<vector<hashed_string>> listName{ vector<hashed_string>{} };
        string_view                     remaining = text;
        while ( remaining.empty() == false )
        {
            uint64      length = 0;
            string_view afterLength;
            const bool  bHeader = StringUtil::parseDecimalPrefix( remaining, length, afterLength, remaining.size() ) && afterLength.empty() == false && afterLength.front() == ':';
            if ( bHeader == false || length > afterLength.size() - 1 )
            {
                listName.reset();
                return listName;
            }
            listName->push_back( hashed_string( afterLength.substr( 1, static_cast<size_t>( length ) ) ) );
            remaining = afterLength.substr( 1 + static_cast<size_t>( length ) );
        }
        return listName;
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
