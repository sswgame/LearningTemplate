#include "pch.h"

#include "Editor/Panels/Asset/Material/Model/MaterialGraphViewModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/Material/MaterialGraphCooker.h"
#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct MaterialGraphViewModelInternal
        {
            /** @brief 노드 종류의 에셋 칸(하위 그래프 · 층은 그래프, 그 밖(텍스처 파라미터)은 텍스처)에 에셋 @p path 를 넣습니다. 종류가 다르면 칸이 이유를 남기고 false 입니다. 원본 이미지는 쿠킹본으로 풀어 넣는다. */
            [[nodiscard]] static bool assignAsset( MaterialGraphNodeDef& node, string_view path )
            {
                const MaterialGraphNodeKind* const pKind  = MaterialGraphNodeRegistry::find( node._kind );
                const bool                         bGraph = pKind != nullptr && ( pKind->getRole() == MaterialGraphNodeRole::Subgraph || pKind->getRole() == MaterialGraphNodeRole::Layer );
                return bGraph ? node._subgraph.assign( path ) : node._texture.assign( TextureImporter::resolveTextureAsset( path ) );
            }

            /** @brief 노드 종류가 @p name 을 에셋 설정으로 선언했으면 true 입니다(`CustomFunction` 의 `File`). */
            [[nodiscard]] static bool isAssetValue( const MaterialGraphNodeDef& node, string_view name )
            {
                const MaterialGraphNodeKind* const    pKind = MaterialGraphNodeRegistry::find( node._kind );
                const MaterialGraphSettingInfo* const pInfo = pKind != nullptr ? pKind->findSetting( name ) : nullptr;
                return pInfo != nullptr && pInfo->_type == MaterialGraphValueKind::Asset;
            }
        };
    } // namespace

    MaterialGraphViewModel::MaterialGraphViewModel()
        : _graph{}
        , _packKinds{}
        , _result{}
        , _listCanvasIssue{}
        , _canvasIssueGeneration{ 1 }
        , _preview{}
        , _listNodePin{}
        , _nodeIDs{}
        , _listCanvasLink{}
        , _basePath{}
        , _previewPath{}
        , _previewShaderPath{}
        , _pendingEdit{}
        , _previewFramesLeft{ 0 }
        , _seenAssetReloadCount{ getAssetReloadCount() } // 창을 만들기 전의 리로드는 이미 디스크에 있다
        , _selectedNode{}
        , _pendingPlacedNode{ constant::invalid_index::kInt32 }
        , _placingNode{ constant::invalid_index::kInt32 }
        , _bCompileDirty{ SW_TRUE }
        , _bPreviewDirty{ SW_TRUE }
        , _bSubgraph{ SW_FALSE }
        , _bLinksDirty{ SW_TRUE }
    {
    }

    void MaterialGraphViewModel::reloadPackKinds()
    {
        _bCompileDirty        = SW_TRUE;
        _seenAssetReloadCount = getAssetReloadCount();
        (void)_packKinds.loadAll( editor::getSubsystem<AssetPaths>().getRootFolderPath() ); // 문제는 읽기가 오류로 남겼다 — 그 종류를 쓰는 노드는 모르는 종류로 진다
    }

    uint32 MaterialGraphViewModel::getAssetReloadCount()
    {
        const HotReloadTrackerSubsystem* const pTracker = editor::findSubsystem<HotReloadTrackerSubsystem>();
        return pTracker != nullptr ? pTracker->getAttemptCount( HotReloadKind::Asset ) : 0;
    }

    void MaterialGraphViewModel::applyChangedSources( string_view documentPath )
    {
        if ( getAssetReloadCount() == _seenAssetReloadCount )
            return;
        // 팩 노드 선언 · 붙여 넣는 `.hlsli` 가 바뀌었을 수 있다. 이 창이 옛 선언을 쥔 동안에는 핫 리로드의 재생성도 옛 선언을 쓰므로, 새로 읽은 뒤 생성물을 한 번 더 맞춘다.
        reloadPackKinds();
        rebuildPins();
        _bPreviewDirty = SW_TRUE;
        (void)MaterialGraphCooker::refreshForChangedSource( editor::getSubsystem<AssetPaths>(), documentPath );
    }

    ToolAssetLoadResult MaterialGraphViewModel::readDocument( string_view path, MaterialGraphDocument& outStaged, string& /*outStatus*/ ) const
    {
        string text;
        if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false || outStaged._graph.loadFromDetachedText( text, path ) == false )
            return ToolAssetLoadResult::Malformed; // 읽기가 오류를 남긴다
        outStaged._basePath = DataInheritance::findBasePath( text );
        return ToolAssetLoadResult::Loaded;
    }

    void MaterialGraphViewModel::applyDocument( string_view /*path*/, MaterialGraphDocument&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _graph    = std::move( staged._graph );
        _basePath = std::move( staged._basePath );
        resetCanvasState();
        _pendingEdit = MaterialGraphEdit{};
        _previewPath.clear();
        _bCompileDirty = SW_TRUE;
        _bPreviewDirty = SW_TRUE;
        _nodeIDs.reset();
        rebuildPins();
    }

    void MaterialGraphViewModel::resetCanvasState()
    {
        _selectedNode.clear();
        _pendingPlacedNode = constant::invalid_index::kInt32;
        _placingNode       = constant::invalid_index::kInt32;
    }

    bool MaterialGraphViewModel::restore( string_view xmlText )
    {
        if ( _graph.restoreFromSnapshotText( xmlText, "<undo>" ) == false ) // 실패하면 사본은 그대로다
        {
            SW_LOG_ERROR_ID( "MaterialGraphPanel.UndoUnreadable", "Material graph undo snapshot could not be read - the graph is kept as it was" );
            return false;
        }
        resetCanvasState();
        _bCompileDirty = SW_TRUE;
        _bPreviewDirty = SW_TRUE;
        rebuildPins();
        return true;
    }

    bool MaterialGraphViewModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath )
    {
        if ( MaterialGraphCompileResult::isSubgraph( _graph ) == false )
        {
            MaterialGraphCompileResult result;
            if ( MaterialGraphCompileResult::compile( _graph, "<save>", result ) == false )
            {
                for ( const MaterialGraphIssue& issue : result._listIssue )
                {
                    SW_LOG_WARNING_ID( "MaterialGraphPanel.SaveBlocked", "Material graph not saved: node '%#': [%#] %#", issue._nodeName, issue._id, issue._message );
                }
                return false;
            }
        }
        return writer.save( diskPath, [this]( const AbsolutePath& writable )
        { return _graph.saveToFile( writable, AssetID{ _basePath } ); } ) == AssetWriteResult::Written;
    }

    void MaterialGraphViewModel::publishEdit()
    {
        if ( _pendingEdit._pLabel == nullptr )
            return;
        const utf8* const pLabel = _pendingEdit._pLabel;
        _pendingEdit             = MaterialGraphEdit{};
        getEditRecorder().notifyEdited( pLabel );
    }

    void MaterialGraphViewModel::recordEdit( const utf8* pLabel, bool bChangesShader )
    {
        _pendingEdit = MaterialGraphEdit{ pLabel };
        if ( bChangesShader == false )
            return;
        _bCompileDirty = SW_TRUE;
        _bPreviewDirty = SW_TRUE;
        _bLinksDirty   = SW_TRUE; // 링크를 고치는 편집은 모두 셰이더를 바꾼다(잇기 · 끊기 · 지우기 · 값)
    }

    void MaterialGraphViewModel::rebuildCanvasLinks()
    {
        _bLinksDirty = SW_FALSE;
        _listCanvasLink.clear();
        const size_t nodeCount = _graph._listNode.size();
        for ( size_t readerIndex = 0; readerIndex < nodeCount; ++readerIndex )
        {
            const uint32                        reader    = static_cast<uint32>( readerIndex );
            const vector<MaterialGraphPinInfo>& listInput = _listNodePin[readerIndex]._listInput;
            for ( uint32 slot = 0; slot < static_cast<uint32>( listInput.size() ); ++slot )
            {
                const MaterialGraphLink* pLink = _graph._listNode[readerIndex].findLink( listInput[slot]._name );
                const optional<uint32>   from  = pLink != nullptr ? _graph.findNodeIndex( pLink->_fromNode ) : nullopt;
                if ( from.has_value() == false )
                    continue;
                const vector<MaterialGraphPinInfo>& listOutput = _listNodePin[*from]._listOutput;
                for ( uint32 outputSlot = 0; outputSlot < static_cast<uint32>( listOutput.size() ); ++outputSlot )
                {
                    if ( listOutput[outputSlot]._name == pLink->_fromPin )
                        _listCanvasLink.push_back( MaterialGraphCanvasLink{ makeInputPinID( reader, slot ), makeOutputPinID( *from, outputSlot ) } );
                }
            }
        }
    }

    void MaterialGraphViewModel::rebuildPins()
    {
        _bLinksDirty = SW_TRUE; // 노드 id · 핀이 바뀌었다
        _listNodePin.clear();
        _listNodePin.resize( _graph._listNode.size() );
        vector<string_view> listName;
        for ( const MaterialGraphNodeDef& node : _graph._listNode )
        {
            listName.push_back( node._name );
        }
        _nodeIDs.rebuild( listName ); // 지우기 · 되돌리기로 번호가 밀려도 남은 노드는 이름으로 옛 id 를 이어 받는다
        for ( size_t nodeIndex = 0; nodeIndex < _graph._listNode.size(); ++nodeIndex )
        {
            rebuildNodePins( nodeIndex );
        }
    }

    void MaterialGraphViewModel::rebuildNodePins( size_t nodeIndex )
    {
        _bLinksDirty                     = SW_TRUE;
        const MaterialGraphNodeDef& node = _graph._listNode[nodeIndex];
        NodePins&                   pins = _listNodePin[nodeIndex];
        // 모르는 종류 · 읽지 못한 하위 그래프는 핀 없이 그린다 — 컴파일 문제가 노드에 이유를 붙인다.
        (void)MaterialGraphCompileResult::collectNodePins( node, pins._listInput, pins._listOutput );
        if ( pins._listInput.size() > kOutputPinBase || pins._listOutput.size() > kOutputPinBase )
        {
            SW_LOG_ERROR_ID( "MaterialGraphPanel.TooManyPins", "Material graph node '%#' has more than %# input or output pins - the rest are not shown", node._name, kOutputPinBase );
            if ( pins._listInput.size() > kOutputPinBase )
                pins._listInput.resize( kOutputPinBase );
            if ( pins._listOutput.size() > kOutputPinBase )
                pins._listOutput.resize( kOutputPinBase );
        }
    }

    optional<uint32> MaterialGraphViewModel::findNodeIndexByID( uint32 nodeID ) const
    {
        return _nodeIDs.findIndex( nodeID );
    }

    bool MaterialGraphViewModel::tryDecodePin( uint32 pinID, uint32& outNodeIndex, uint32& outSlot, bool& outbInput ) const
    {
        const uint32           slot      = pinID % kPinScale;
        const optional<uint32> nodeIndex = findNodeIndexByID( pinID / kPinScale );
        if ( nodeIndex.has_value() == false )
            return false;
        outNodeIndex          = *nodeIndex;
        outbInput             = slot < kOutputPinBase;
        outSlot               = outbInput ? slot : slot - kOutputPinBase;
        const size_t pinCount = outbInput ? _listNodePin[outNodeIndex]._listInput.size() : _listNodePin[outNodeIndex]._listOutput.size();
        return outSlot < pinCount;
    }

    bool MaterialGraphViewModel::usesNode( uint32 fromIndex, uint32 targetIndex, vector<uint8>& inoutListSeen ) const
    {
        if ( fromIndex == targetIndex )
            return true;
        if ( inoutListSeen[fromIndex] != 0 )
            return false;
        inoutListSeen[fromIndex] = 1;
        for ( const MaterialGraphLink& link : _graph._listNode[fromIndex]._listLink )
        {
            const optional<uint32> upstream = _graph.findNodeIndex( link._fromNode );
            if ( upstream.has_value() && usesNode( *upstream, targetIndex, inoutListSeen ) )
                return true;
        }
        return false;
    }

    bool MaterialGraphViewModel::connectPins( uint32 fromPin, uint32 toPin )
    {
        uint32     fromNode       = 0;
        uint32     fromSlot       = 0;
        uint32     toNode         = 0;
        uint32     toSlot         = 0;
        bool       bFromIn        = false;
        bool       bToIn          = false;
        const bool bDecoded       = tryDecodePin( fromPin, fromNode, fromSlot, bFromIn ) && tryDecodePin( toPin, toNode, toSlot, bToIn );
        const bool bOutputToInput = bDecoded && bFromIn == false && bToIn;
        if ( bOutputToInput == false )
            return false;
        vector<uint8> listSeen;
        listSeen.resize( _graph._listNode.size() );
        if ( usesNode( fromNode, toNode, listSeen ) )
            return false;

        MaterialGraphLink newLink;
        newLink._pin                         = _listNodePin[toNode]._listInput[toSlot]._name;
        newLink._fromNode                    = _graph._listNode[fromNode]._name;
        newLink._fromPin                     = _listNodePin[fromNode]._listOutput[fromSlot]._name;
        vector<MaterialGraphLink>& listLink  = _graph._listNode[toNode]._listLink;
        bool                       bReplaced = false;
        for ( MaterialGraphLink& link : listLink )
        {
            if ( link._pin != newLink._pin )
                continue;
            link      = newLink;
            bReplaced = true;
        }
        if ( bReplaced == false )
            listLink.push_back( std::move( newLink ) );
        recordEdit( "Connect Material Graph Pins", true );
        return true;
    }

    bool MaterialGraphViewModel::disconnectInputPin( uint32 inputPin )
    {
        uint32 nodeIndex = 0;
        uint32 slot      = 0;
        bool   bInput    = false;
        if ( tryDecodePin( inputPin, nodeIndex, slot, bInput ) == false || bInput == false )
            return false;
        const string& pinName = _listNodePin[nodeIndex]._listInput[slot]._name;
        VectorUtil::removeIf( _graph._listNode[nodeIndex]._listLink, [&pinName]( const MaterialGraphLink& link )
        { return link._pin == pinName; } );
        recordEdit( "Disconnect Material Graph Pin", true );
        return true;
    }

    bool MaterialGraphViewModel::addNode( string_view kindName, const float2& canvasPosition )
    {
        return addAssetNode( kindName, canvasPosition, string_view{} );
    }

    bool MaterialGraphViewModel::addAssetNode( string_view kindName, const float2& canvasPosition, string_view assetPath )
    {
        if ( MaterialGraphNodeRegistry::find( kindName ) == nullptr )
            return false;
        MaterialGraphNodeDef node;
        node._kind     = string{ kindName };
        node._position = canvasPosition;
        if ( MaterialGraphViewModelInternal::assignAsset( node, assetPath ) == false )
            return false; // 종류가 다른 에셋을 놓았다 — 칸이 이유를 남겼다
        node._name = EditorNaming::makeNumbered( kindName, "", 1, [this]( string_view candidate )
        { return _graph.findNodeIndex( candidate ).has_value(); } );
        _graph._listNode.push_back( std::move( node ) );
        const int32 nodeIndex = static_cast<int32>( _graph._listNode.size() ) - 1;
        _selectedNode.select( nodeIndex );
        _pendingPlacedNode = nodeIndex;
        rebuildPins();
        recordEdit( "Add Material Graph Node", true );
        return true;
    }

    void MaterialGraphViewModel::removeNodes( const vector<uint32>& listNodeID )
    {
        if ( listNodeID.empty() )
            return;
        // 전체 선택 삭제는 노드 · 링크마다 지울 목록을 훑으면 N^2 이므로 집합으로 찾는다.
        unordered_set<string> uniqueRemoved;
        for ( const uint32 nodeID : listNodeID )
        {
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                uniqueRemoved.insert( _graph._listNode[*nodeIndex]._name );
        }
        VectorUtil::removeIf( _graph._listNode, [&uniqueRemoved]( const MaterialGraphNodeDef& node )
        { return ContainerUtil::contains( uniqueRemoved, node._name ); } );
        for ( MaterialGraphNodeDef& node : _graph._listNode )
        {
            VectorUtil::removeIf( node._listLink, [&uniqueRemoved]( const MaterialGraphLink& link )
            { return ContainerUtil::contains( uniqueRemoved, link._fromNode ); } );
        }
        resetCanvasState();
        rebuildPins();
        recordEdit( "Delete Material Graph Node", true );
    }

    void MaterialGraphViewModel::beginCanvasFrame()
    {
        _placingNode       = _pendingPlacedNode;
        _pendingPlacedNode = constant::invalid_index::kInt32;
        if ( _bLinksDirty == SW_TRUE )
            rebuildCanvasLinks();
    }

    void MaterialGraphViewModel::recordNodePosition( uint32 nodeIndex, const float2& position )
    {
        if ( isPlacingNode( nodeIndex ) )
            return;
        float2&    stored = _graph._listNode[nodeIndex]._position;
        const bool bMoved = MathUtil::abs( stored._x - position._x ) > kMoveEpsilon || MathUtil::abs( stored._y - position._y ) > kMoveEpsilon;
        if ( bMoved == false )
            return;
        stored = position;
        recordEdit( "Move Material Graph Node", false );
    }

    void MaterialGraphViewModel::selectNodeByID( uint32 nodeID )
    {
        const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
        _selectedNode.select( nodeIndex.has_value() ? static_cast<int32>( *nodeIndex ) : ListSelection::kNone );
    }

    string MaterialGraphViewModel::readValue( uint32 nodeIndex, string_view name, string_view defaultText ) const
    {
        const MaterialGraphNodeDef& node   = _graph._listNode[nodeIndex];
        const MaterialGraphValue*   pValue = node.findValue( name );
        string                      text   = pValue != nullptr ? pValue->_value : string{ defaultText };
        if ( MaterialGraphViewModelInternal::isAssetValue( node, name ) == false )
            return text;
        const expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text ); // 칸 값은 참조 하나다
        return target.has_value() ? target->_path : text;
    }

    void MaterialGraphViewModel::setValue( uint32 nodeIndex, string_view name, string_view text )
    {
        MaterialGraphNodeDef& node    = _graph._listNode[nodeIndex];
        const string          written = MaterialGraphViewModelInternal::isAssetValue( node, name ) ? AssetIndex::makeIndexedReferenceText( text ) : string{ text };
        bool                  bSet    = false;
        for ( MaterialGraphValue& value : node._listValue )
        {
            if ( value._name != name )
                continue;
            value._value = written;
            bSet         = true;
        }
        if ( bSet == false )
        {
            MaterialGraphValue value;
            value._name  = string{ name };
            value._value = written;
            node._listValue.push_back( std::move( value ) );
        }
        rebuildNodePins( nodeIndex ); // 하위 그래프 입력 노드의 `Type` · `Name` 이 그 노드의 핀을 바꾼다(핀은 노드 정의 하나로 정해진다)
        recordEdit( "Edit Material Graph Value", true );
    }

    void MaterialGraphViewModel::setAssetPath( uint32 nodeIndex, string_view path )
    {
        if ( MaterialGraphViewModelInternal::assignAsset( _graph._listNode[nodeIndex], path ) == false )
            return; // 종류가 다른 에셋이다 — 칸이 이유를 남겼다
        rebuildNodePins( nodeIndex );
        recordEdit( "Edit Material Graph Asset", true );
    }

    void MaterialGraphViewModel::refreshCompile( string_view documentPath )
    {
        applyChangedSources( documentPath );
        if ( _bCompileDirty == SW_FALSE )
            return;
        // 문서를 여는 프레임의 창 구간(`GT.Editor.panel.materialgraph`)이 167 ms 다 — 이 구간과 `GT.Editor.materialGraph.preview` 를 뺀 것이 캔버스를 처음 그리는 몫이다.
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.materialGraph.compile" );
        _bCompileDirty = SW_FALSE;
        _bSubgraph     = MaterialGraphCompileResult::isSubgraph( _graph ) ? SW_TRUE : SW_FALSE;
        _result        = MaterialGraphCompileResult{};
        if ( _bSubgraph == SW_FALSE )
            (void)MaterialGraphCompileResult::compile( _graph, documentPath, _result ); // 문제는 결과에 남아 노드에 붙는다
        // 노드 id 표(`_nodeIDs`)를 바꾸는 길(`rebuildPins`)은 모두 컴파일을 더럽히므로 문제 목록의 id 도 여기서 맞는다.
        _listCanvasIssue.clear();
        for ( const MaterialGraphIssue& issue : _result._listIssue )
        {
            // 하위 그래프 안의 문제(`바깥/안`)는 바깥 노드에 붙인다.
            const string_view      outerName{ string_view( issue._nodeName ).substr( 0, issue._nodeName.find( '/' ) ) };
            const optional<uint32> nodeIndex = _graph.findNodeIndex( outerName );
            if ( nodeIndex.has_value() )
                _listCanvasIssue.push_back( EditorGraphNodeIssue{ makeNodeID( *nodeIndex ), issue._message } );
        }
        ++_canvasIssueGeneration;
    }

    void MaterialGraphViewModel::populatePreview( Scene& scene )
    {
        _preview.populateScene( scene );
        _previewPath.clear();
        _previewShaderPath.clear();
        _bPreviewDirty = SW_TRUE;
    }

    void MaterialGraphViewModel::refreshPreview( Scene* pScene, string_view documentPath )
    {
        if ( _previewFramesLeft > 0 )
            --_previewFramesLeft;
        const bool bWaiting = pScene == nullptr || _bPreviewDirty == SW_FALSE || _previewFramesLeft > 0 || documentPath.empty();
        if ( bWaiting )
            return;
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.materialGraph.preview" ); // 미리보기 머티리얼 · 셰이더 파일을 쓰고 갈아 끼운다
        _previewFramesLeft   = kPreviewIntervalFrames;
        _bPreviewDirty       = SW_FALSE;
        const bool bCompiled = _result._listIssue.empty() && _result._hlsl.empty() == false;
        if ( _bSubgraph != SW_FALSE || bCompiled == false )
            return;
        MaterialGraphCooker paths;
        if ( MaterialGraphCooker::makeGeneratedPaths( documentPath, paths ) == false )
            return;
        const MaterialGraphCooker previewPaths = MaterialGraphCooker::makePreviewPaths( paths );
        const AssetPaths&         assetPaths   = editor::getSubsystem<AssetPaths>();
        uint32                    writtenCount = 0;
        if ( MaterialGraphCooker::writeGenerated( assetPaths, documentPath, previewPaths, _result, &writtenCount ) == false )
            return;
        _previewShaderPath = MaterialGraphCooker::makeShaderPath( previewPaths, _result );
        if ( _previewPath == previewPaths._materialPath )
        {
            if ( writtenCount > 0 )
                (void)editor::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().reload( AssetID{ _previewPath } ); // 실패는 캐시가 오류로 남기고 미리보기는 이전 판을 그린다
            return;
        }
        _previewPath = previewPaths._materialPath;
        _preview.syncPreviewSubject( pScene, _previewPath );
    }

    optional<string> MaterialGraphViewModel::findPreviewCompileFailure() const
    {
        if ( _previewShaderPath.empty() )
            return nullopt;
        return editor::getSubsystem<ShaderCacheSubsystem>().findCompileFailure( _previewShaderPath );
    }

    void MaterialGraphViewModel::markCommentsEdited( EditorGraphCommentEdit edit )
    {
        static constexpr const utf8* kArrLabel[] = { "Add Material Graph Comment", "Rename Material Graph Comment", "Move Material Graph Comment", "Delete Material Graph Comment" };
        recordEdit( kArrLabel[static_cast<uint32>( edit )], false );
    }
} // namespace sw::editor
