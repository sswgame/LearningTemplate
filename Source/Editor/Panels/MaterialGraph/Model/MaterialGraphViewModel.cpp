#include "pch.h"

#include "Editor/Panels/MaterialGraph/Model/MaterialGraphViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Tools/Material/MaterialGraphGeneratedPaths.h"
#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"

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
        };
    } // namespace

    MaterialGraphViewModel::MaterialGraphViewModel()
        : _graph{}
        , _packKinds{}
        , _result{}
        , _preview{}
        , _listNodePin{}
        , _basePath{}
        , _previewPath{}
        , _pendingEdit{}
        , _previewFramesLeft{ 0 }
        , _selectedNode{}
        , _pendingPlacedNode{ constant::invalid_index::kInt32 }
        , _placingNode{ constant::invalid_index::kInt32 }
        , _bCompileDirty{ SW_TRUE }
        , _bPreviewDirty{ SW_TRUE }
        , _bSubgraph{ SW_FALSE }
    {
    }

    void MaterialGraphViewModel::reloadPackKinds()
    {
        _bCompileDirty = SW_TRUE;
        (void)_packKinds.loadAll( editor::getSubsystem<AssetPaths>().getRootFolderPath() ); // 문제는 읽기가 오류로 남겼다 — 그 종류를 쓰는 노드는 모르는 종류로 진다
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
        _listNodePin.clear(); // 새 문서는 id 1 부터 파일 순서로 받는다 — 캔버스 저장 파일의 노드 상태가 같은 노드에 붙는다
        _nextNodeID = 1;
        rebuildPins();
    }

    void MaterialGraphViewModel::resetCanvasState()
    {
        _selectedNode.clear();
        _pendingPlacedNode = constant::invalid_index::kInt32;
        _placingNode       = constant::invalid_index::kInt32;
    }

    void MaterialGraphViewModel::restore( string_view xmlText )
    {
        resetCanvasState();
        if ( _graph.loadFromDetachedText( xmlText, "<undo>" ) == false )
        {
            SW_LOG_ERROR_ID( "MaterialGraphPanel.UndoUnreadable", "Material graph undo snapshot could not be read - showing an empty graph" );
            _graph = MaterialGraphDef{};
        }
        _bCompileDirty = SW_TRUE;
        _bPreviewDirty = SW_TRUE;
        rebuildPins();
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
    }

    void MaterialGraphViewModel::rebuildPins()
    {
        vector<NodePins> listOld = std::move( _listNodePin );
        _listNodePin.clear();
        _listNodePin.resize( _graph._listNode.size() );
        for ( size_t nodeIndex = 0; nodeIndex < _graph._listNode.size(); ++nodeIndex )
        {
            const MaterialGraphNodeDef& node = _graph._listNode[nodeIndex];
            NodePins&                   pins = _listNodePin[nodeIndex];
            pins._nodeName                   = node._name;
            // 지우기 · 되돌리기로 번호가 밀려도 남은 노드는 이름으로 옛 id 를 이어 받는다. 받은 id 는 0 으로 비워 같은 이름이 둘이어도 한 번만 준다.
            for ( NodePins& old : listOld )
            {
                if ( old._nodeID == 0 || old._nodeName != node._name )
                    continue;
                pins._nodeID = old._nodeID;
                old._nodeID  = 0;
                break;
            }
            if ( pins._nodeID == 0 )
                pins._nodeID = _nextNodeID++;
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
    }

    optional<uint32> MaterialGraphViewModel::findNodeIndexByID( uint32 nodeID ) const
    {
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( _listNodePin.size() ); ++nodeIndex )
        {
            if ( nodeID != 0 && _listNodePin[nodeIndex]._nodeID == nodeID )
                return nodeIndex;
        }
        return nullopt;
    }

    bool MaterialGraphViewModel::tryDecodePin( uint32 pinID, uint32& outNodeIndex, uint32& outSlot, bool& outbInput ) const
    {
        const uint32           slot      = pinID % kPinScale;
        const optional<uint32> nodeIndex = findNodeIndexByID( pinID / kPinScale );
        if ( nodeIndex.has_value() == false )
            return false;
        outNodeIndex          = *nodeIndex;
        outbInput             = slot < kOutputPinBase;
        outSlot               = static_cast<uint32>( outbInput ? slot : slot - kOutputPinBase );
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
        uint32 fromNode = 0;
        uint32 fromSlot = 0;
        uint32 toNode   = 0;
        uint32 toSlot   = 0;
        bool   bFromIn  = false;
        bool   bToIn    = false;
        if ( tryDecodePin( fromPin, fromNode, fromSlot, bFromIn ) == false || tryDecodePin( toPin, toNode, toSlot, bToIn ) == false || bFromIn || bToIn == false )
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
        for ( uint32 number = 1; node._name.empty(); ++number )
        {
            fixed_string<constant::buffer::kMax64> name;
            name.assignFormatTruncated( "%#%#", kindName, number );
            if ( _graph.findNodeIndex( name.c_str() ).has_value() == false )
                node._name = name.c_str();
        }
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
        vector<string> listRemoved;
        for ( const uint32 nodeID : listNodeID )
        {
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                listRemoved.push_back( _graph._listNode[*nodeIndex]._name );
        }
        VectorUtil::removeIf( _graph._listNode, [&listRemoved]( const MaterialGraphNodeDef& node )
        { return VectorUtil::contains( listRemoved, node._name ); } );
        for ( MaterialGraphNodeDef& node : _graph._listNode )
        {
            VectorUtil::removeIf( node._listLink, [&listRemoved]( const MaterialGraphLink& link )
            { return VectorUtil::contains( listRemoved, link._fromNode ); } );
        }
        resetCanvasState();
        rebuildPins();
        recordEdit( "Delete Material Graph Node", true );
    }

    void MaterialGraphViewModel::beginCanvasFrame()
    {
        _placingNode       = _pendingPlacedNode;
        _pendingPlacedNode = constant::invalid_index::kInt32;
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
        const MaterialGraphValue* pValue = _graph._listNode[nodeIndex].findValue( name );
        return pValue != nullptr ? pValue->_value : string{ defaultText };
    }

    void MaterialGraphViewModel::setValue( uint32 nodeIndex, string_view name, string_view text )
    {
        MaterialGraphNodeDef& node = _graph._listNode[nodeIndex];
        bool                  bSet = false;
        for ( MaterialGraphValue& value : node._listValue )
        {
            if ( value._name != name )
                continue;
            value._value = string{ text };
            bSet         = true;
        }
        if ( bSet == false )
        {
            MaterialGraphValue value;
            value._name  = string{ name };
            value._value = string{ text };
            node._listValue.push_back( std::move( value ) );
        }
        rebuildPins(); // 하위 그래프 입력 노드의 `Type` · `Name` 이 핀을 바꾼다
        recordEdit( "Edit Material Graph Value", true );
    }

    void MaterialGraphViewModel::setAssetPath( uint32 nodeIndex, string_view path )
    {
        if ( MaterialGraphViewModelInternal::assignAsset( _graph._listNode[nodeIndex], path ) == false )
            return; // 종류가 다른 에셋이다 — 칸이 이유를 남겼다
        rebuildPins();
        recordEdit( "Edit Material Graph Asset", true );
    }

    void MaterialGraphViewModel::refreshCompile( string_view documentPath )
    {
        if ( _bCompileDirty == SW_FALSE )
            return;
        _bCompileDirty = SW_FALSE;
        _bSubgraph     = MaterialGraphCompileResult::isSubgraph( _graph ) ? SW_TRUE : SW_FALSE;
        _result        = MaterialGraphCompileResult{};
        if ( _bSubgraph == SW_FALSE )
            (void)MaterialGraphCompileResult::compile( _graph, documentPath, _result ); // 문제는 결과에 남아 노드에 붙는다
    }

    void MaterialGraphViewModel::populatePreview( Scene& scene )
    {
        _preview.populateScene( scene );
        _previewPath.clear();
        _bPreviewDirty = SW_TRUE;
    }

    void MaterialGraphViewModel::refreshPreview( Scene* pScene, string_view documentPath )
    {
        if ( _previewFramesLeft > 0 )
            --_previewFramesLeft;
        const bool bWaiting = pScene == nullptr || _bPreviewDirty == SW_FALSE || _previewFramesLeft > 0 || documentPath.empty();
        if ( bWaiting )
            return;
        _previewFramesLeft = kPreviewIntervalFrames;
        _bPreviewDirty     = SW_FALSE;
        if ( _bSubgraph != SW_FALSE || _result._listIssue.empty() == false || _result._hlsl.empty() )
            return;
        MaterialGraphGeneratedPaths paths;
        if ( MaterialGraphGeneratedPaths::makeGeneratedPaths( documentPath, paths ) == false )
            return;
        const MaterialGraphGeneratedPaths previewPaths = MaterialGraphGeneratedPaths::makePreviewPaths( paths );
        const AssetPaths&                 assetPaths   = editor::getSubsystem<AssetPaths>();
        uint32                            writtenCount = 0;
        if ( MaterialGraphGeneratedPaths::writeGenerated( assetPaths, documentPath, previewPaths, _result, &writtenCount ) == false )
            return;
        if ( _previewPath == previewPaths._materialPath )
        {
            if ( writtenCount > 0 )
                (void)editor::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().reload( AssetID{ _previewPath } ); // 실패는 캐시가 오류로 남기고 미리보기는 이전 판을 그린다
            return;
        }
        _previewPath = previewPaths._materialPath;
        _preview.syncPreviewSubject( pScene, _previewPath );
    }

    const DocumentEditRecorder& MaterialGraphViewModel::getEditRecorder() const
    {
        SW_ASSERT( _pEditRecorder != nullptr ); // 문서 패널이 만들 때 건다(`registerDocumentEditRecorder`)
        return *_pEditRecorder;
    }

    void MaterialGraphViewModel::markCommentsEdited( EditorGraphCommentEdit edit )
    {
        static constexpr const utf8* kArrLabel[] = { "Add Material Graph Comment", "Rename Material Graph Comment", "Move Material Graph Comment", "Delete Material Graph Comment" };
        recordEdit( kArrLabel[static_cast<uint32>( edit )], false );
    }
} // namespace sw::editor
