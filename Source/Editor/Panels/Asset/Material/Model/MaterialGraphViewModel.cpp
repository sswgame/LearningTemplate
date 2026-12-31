#include "pch.h"

#include "Editor/Panels/Asset/Material/Model/MaterialGraphViewModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/Material/MaterialGraphCooker.h"
#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"
#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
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
            [[nodiscard]] static bool assignAsset( const MaterialGraphNodeLibrary& types, MaterialGraphNodeDef& node, string_view path )
            {
                const MaterialGraphNodeType* const pType  = types.find( node._type );
                const bool                         bGraph = pType != nullptr && ( pType->getRole() == MaterialGraphNodeRole::Subgraph || pType->getRole() == MaterialGraphNodeRole::Layer );
                return bGraph ? node._subgraph.assign( path ) : node._texture.assign( TextureImporter::resolveTextureAsset( path ) );
            }

            /** @brief 노드 종류가 @p name 을 에셋 설정으로 선언했으면 true 입니다(`CustomFunction` 의 `File`). */
            [[nodiscard]] static bool isAssetValue( const MaterialGraphNodeLibrary& types, const MaterialGraphNodeDef& node, string_view name )
            {
                const MaterialGraphNodeType* const              pType = types.find( node._type );
                const MaterialGraphNodeType::SettingInfo* const pInfo = pType != nullptr ? pType->findSetting( name ) : nullptr;
                return pInfo != nullptr && pInfo->_type == MaterialGraphValueType::Asset;
            }

            /** @brief 팩 선언 파일을 모아 읽는 워커 본문입니다. 훑기 · 읽기에 져도 읽은 만큼의 표를 돌려준다(오류는 훑기 · 읽기가 남기고, 빠진 종류를 쓰는 노드는 모르는 종류로 진다) — 값이 없으면 창이 "불러오는 중" 에 머문다. */
            [[nodiscard]] static optional<shared_ptr<const MaterialGraphNodeLibrary>> loadPackTypes( const AbsolutePath& contentRoot, const StopToken& /*stopToken*/ )
            {
                const shared_ptr<MaterialGraphNodeLibrary> pTypes = sw::make_shared<MaterialGraphNodeLibrary>();
                (void)pTypes->loadFiles( MaterialGraphCooker::collectSources( contentRoot )._listLibraryID );
                return shared_ptr<const MaterialGraphNodeLibrary>{ pTypes };
            }

            /** @brief 그래프 사본을 컴파일하는 워커 본문입니다. 문제는 결과에 남아 노드에 붙는다. */
            [[nodiscard]] static optional<MaterialGraphCompileResult> compileGraph( const MaterialGraphCompileInput& input, const StopToken& /*stopToken*/ )
            {
                MaterialGraphCompileResult result;
                (void)MaterialGraphCompileResult::compile( input._graph, *input._pTypes, input._graphID, result );
                return result;
            }

            /** @brief 미리보기 머티리얼 · 셰이더 파일을 쓰는 워커 본문입니다. 쓰지 못해도 빈 경로를 돌려준다(오류는 쓰기가 남긴다) — 값이 없으면 다음 편집을 쓰지 못한다. */
            [[nodiscard]] static optional<MaterialGraphPreviewFiles> writePreview( const MaterialGraphPreviewInput& input, const StopToken& /*stopToken*/ )
            {
                MaterialGraphPreviewFiles files;
                files._graphID = input._graphID;
                MaterialGraphCooker paths;
                if ( MaterialGraphCooker::tryMakeGeneratedPaths( input._graphID, paths ) == false )
                    return files;
                const MaterialGraphCooker previewPaths = MaterialGraphCooker::makePreviewPaths( paths );
                if ( MaterialGraphCooker::writeGenerated( *input._pAssetPaths, input._graphID, previewPaths, input._result, &files._writtenCount ) == false )
                    return files;
                files._materialPath = previewPaths._materialPath;
                files._shaderPath   = MaterialGraphCooker::makeShaderPath( previewPaths, input._result );
                return files;
            }
        };
    } // namespace

    MaterialGraphViewModel::MaterialGraphViewModel()
        : _pTypes{ sw::make_shared<MaterialGraphNodeLibrary>() } // 팩 종류를 읽기 전에는 엔진 등록만 든다
        , _packTypeJob{}
        , _compileJob{}
        , _previewJob{}
        , _result{}
        , _listCanvasIssue{}
        , _canvasIssueGeneration{ 1 }
        , _preview{}
        , _listNodePin{}
        , _listCanvasLink{}
        , _basePath{}
        , _previewShaderPath{}
        , _previewFramesLeft{ 0 }
        , _seenAssetReloadCount{ getAssetReloadCount() } // 창을 만들기 전의 리로드는 이미 디스크에 있다
        , _packTypeGeneration{ 0 }
        , _bCompileDirty{ SW_TRUE }
        , _bCompileRunning{ SW_FALSE }
        , _bPreviewDirty{ SW_FALSE } // 첫 컴파일 결과가 켠다
        , _bSubgraph{ SW_FALSE }
        , _bLinksDirty{ SW_TRUE }
    {
    }

    void MaterialGraphViewModel::reloadPackTypes()
    {
        reloadPackTypes( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath() );
    }

    void MaterialGraphViewModel::reloadPackTypes( const AbsolutePath& contentRoot )
    {
        _seenAssetReloadCount = getAssetReloadCount();
        _packTypeJob.start<&MaterialGraphViewModelInternal::loadPackTypes>( "MaterialGraphPackTypes", contentRoot );
    }

    void MaterialGraphViewModel::updatePackTypes()
    {
        shared_ptr<const MaterialGraphNodeLibrary> pTypes;
        if ( _packTypeJob.take( pTypes ) == AsyncLoadState::Ready )
            applyPackTypes( std::move( pTypes ) );
    }

    void MaterialGraphViewModel::applyPackTypes( shared_ptr<const MaterialGraphNodeLibrary>&& pTypes )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.materialGraph.packTypes" );
        _pTypes = std::move( pTypes );
        ++_packTypeGeneration;
        restartCompile();
        rebuildPins();
    }

    void MaterialGraphViewModel::restartCompile()
    {
        _compileJob.discard();
        _bCompileRunning = SW_FALSE;
        _bCompileDirty   = SW_TRUE;
    }

    uint32 MaterialGraphViewModel::getAssetReloadCount()
    {
        const HotReloadTrackerSubsystem* const pTracker = editor::EditorSubsystem::findSubsystem<HotReloadTrackerSubsystem>();
        return pTracker != nullptr ? pTracker->getAttemptCount( HotReloadType::Asset ) : 0;
    }

    void MaterialGraphViewModel::applyChangedSources()
    {
        if ( getAssetReloadCount() == _seenAssetReloadCount )
            return;
        // 팩 노드 선언 · 붙여 넣는 `.hlsli` 가 바뀌었을 수 있다. 새 표가 올 때까지는 앞 표로 그린다.
        reloadPackTypes();
    }

    expected<ReadResult, string> MaterialGraphViewModel::readDocument( string_view path, MaterialGraphDocument& outStaged, string& /*outStatus*/ ) const
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.materialGraph.read" );
        string text;
        if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false || outStaged._graph.loadFromDetachedText( text, path ) == false )
            return ReadResult::Invalid; // 읽기가 오류를 남긴다
        outStaged._basePath = DataInheritance::findBasePath( text );
        return ReadResult::Read;
    }

    void MaterialGraphViewModel::applyDocument( string_view /*path*/, MaterialGraphDocument&& staged, ReadResult /*result*/ ) noexcept
    {
        _graph    = std::move( staged._graph );
        _basePath = std::move( staged._basePath );
        _editState.reset();
        // 앞 문서의 결과가 새 문서의 문제 · 미리보기로 보이지 않게 비운다.
        restartCompile();
        applyCompileResult( MaterialGraphCompileResult{} );
        rebuildPins();
    }

    bool MaterialGraphViewModel::applyText( string_view text )
    {
        if ( _graph.restoreFromSnapshotText( text, "<undo>" ) == false ) // 실패하면 사본은 그대로다
        {
            SW_LOG_ERROR_ID( "MaterialGraphPanel.UndoUnreadable", "Material graph undo snapshot could not be read - the graph is kept as it was" );
            return false;
        }
        _bCompileDirty = SW_TRUE;
        _editState.clearPlacement();
        rebuildPins();
        dropRemovedSelection();
        return true;
    }

    bool MaterialGraphViewModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath )
    {
        // 선언을 읽는 중이면 기다려 갈아 끼운다 — 그 전에는 팩 노드가 모르는 종류라 저장이 막힌다.
        shared_ptr<const MaterialGraphNodeLibrary> pTypes;
        if ( _packTypeJob.waitAndTake( pTypes ) == AsyncLoadState::Ready )
            applyPackTypes( std::move( pTypes ) );
        if ( MaterialGraphCompileResult::isSubgraph( _graph, *_pTypes ) == false )
        {
            // 저장은 결과가 나야 쓸지 정하므로 이 자리에서 컴파일한다(워커의 결과는 앞선 편집의 것일 수 있다).
            MaterialGraphCompileResult result;
            if ( MaterialGraphCompileResult::compile( _graph, *_pTypes, "<save>", result ) == false )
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

    const EditorGraphEditLabels& MaterialGraphViewModel::getEditLabels() const
    {
        static constexpr EditorGraphEditLabels kLabels{
            "Move Material Graph Node", nullptr, nullptr, "Delete Material Graph Node", "Disconnect Material Graph Pin", // 이 그래프는 복사 · 붙여 넣기 · 복제를 하지 않는다
            EnumArray<EditorGraphCommentEdit, const utf8*>::makeKeyed( {
                                                                        { EditorGraphCommentEdit::Add, "Add Material Graph Comment" },
                                                                        { EditorGraphCommentEdit::Rename, "Rename Material Graph Comment" },
                                                                        { EditorGraphCommentEdit::Move, "Move Material Graph Comment" },
                                                                        { EditorGraphCommentEdit::Delete, "Delete Material Graph Comment" },
                                                                        }
               )
        };
        return kLabels;
    }

    void MaterialGraphViewModel::recordEdit( const utf8* pLabel )
    {
        queueEdit( pLabel );
        _bCompileDirty = SW_TRUE;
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
                        _listCanvasLink.push_back( CanvasLink{ makeInputPinID( reader, slot ), makeOutputPinID( *from, outputSlot ) } );
                }
            }
        }
    }

    void MaterialGraphViewModel::rebuildPins()
    {
        _bLinksDirty = SW_TRUE; // 노드 id · 핀이 바뀌었다
        _listNodePin.clear();
        _listNodePin.resize( _graph._listNode.size() );
        rebuildNodeIDs(); // 지우기 · 되돌리기로 번호가 밀려도 남은 노드는 이름으로 옛 id 를 이어 받는다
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
        (void)MaterialGraphCompileResult::collectNodePins( node, *_pTypes, pins._listInput, pins._listOutput );
        if ( pins._listInput.size() > kOutputPinBase || pins._listOutput.size() > kOutputPinBase )
        {
            SW_LOG_ERROR_ID( "MaterialGraphPanel.TooManyPins", "Material graph node '%#' has more than %# input or output pins - the rest are not shown", node._name, kOutputPinBase );
            if ( pins._listInput.size() > kOutputPinBase )
                pins._listInput.resize( kOutputPinBase );
            if ( pins._listOutput.size() > kOutputPinBase )
                pins._listOutput.resize( kOutputPinBase );
        }
    }

    bool MaterialGraphViewModel::tryDecodePin( uint32 pinID, uint32& outNodeIndex, uint32& outSlot, bool& outbInput ) const
    {
        const uint32           slot      = kPinCode.decodeSlot( pinID );
        const optional<uint32> nodeIndex = findNodeIndexByID( kPinCode.decodeNodeID( pinID ) );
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
        recordEdit( "Connect Material Graph Pins" );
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
        recordEdit( getEditLabels()._pDeleteLink );
        return true;
    }

    bool MaterialGraphViewModel::addNode( string_view typeName, const float2& canvasPosition )
    {
        return addAssetNode( typeName, canvasPosition, string_view{} );
    }

    bool MaterialGraphViewModel::addAssetNode( string_view typeName, const float2& canvasPosition, string_view assetPath )
    {
        if ( _pTypes->find( typeName ) == nullptr )
            return false;
        MaterialGraphNodeDef node;
        node._type     = string{ typeName };
        node._position = canvasPosition;
        if ( MaterialGraphViewModelInternal::assignAsset( *_pTypes, node, assetPath ) == false )
            return false; // 종류가 다른 에셋을 놓았다 — 칸이 이유를 남겼다
        node._name = EditorNaming::makeNumbered( typeName, "", 1, [this]( string_view candidate )
        { return _graph.findNodeIndex( candidate ).has_value(); } );
        _graph._listNode.push_back( std::move( node ) );
        rebuildPins();
        _editState.placeOnNextFrame( makeNodeID( getNodeCount() - 1 ) );
        recordEdit( "Add Material Graph Node" );
        return true;
    }

    void MaterialGraphViewModel::applyRemovals( const vector<uint32>& listLinkID, const vector<uint32>& listNodeID )
    {
        for ( const uint32 linkID : listLinkID )
        {
            (void)disconnectInputPin( linkID );
        }
        // 전체 선택 삭제는 노드 · 링크마다 지울 목록을 훑으면 N^2 이므로 집합으로 찾는다.
        unordered_set<string> uniqueRemoved;
        for ( const uint32 nodeID : listNodeID )
        {
            const optional<uint32> nodeIndex = findNodeIndexByID( nodeID );
            if ( nodeIndex.has_value() )
                uniqueRemoved.insert( _graph._listNode[*nodeIndex]._name );
        }
        if ( uniqueRemoved.empty() )
            return;
        VectorUtil::removeIf( _graph._listNode, [&uniqueRemoved]( const MaterialGraphNodeDef& node )
        { return ContainerUtil::contains( uniqueRemoved, node._name ); } );
        for ( MaterialGraphNodeDef& node : _graph._listNode )
        {
            VectorUtil::removeIf( node._listLink, [&uniqueRemoved]( const MaterialGraphLink& link )
            { return ContainerUtil::contains( uniqueRemoved, link._fromNode ); } );
        }
        rebuildPins();
        dropRemovedSelection();
        recordEdit( getEditLabels()._pDeleteNode );
    }

    void MaterialGraphViewModel::beginCanvasFrame()
    {
        EditorNamedGraphEditModel::beginCanvasFrame();
        if ( _bLinksDirty == SW_TRUE )
            rebuildCanvasLinks();
    }

    string MaterialGraphViewModel::readValue( uint32 nodeIndex, string_view name, string_view defaultText ) const
    {
        const MaterialGraphNodeDef& node   = _graph._listNode[nodeIndex];
        const MaterialGraphValue*   pValue = node.findValue( name );
        string                      text   = pValue != nullptr ? pValue->_value : string{ defaultText };
        if ( MaterialGraphViewModelInternal::isAssetValue( *_pTypes, node, name ) == false )
            return text;
        return AssetIndex::toCurrentPath( text ); // 칸 값은 참조 하나다
    }

    void MaterialGraphViewModel::setValue( uint32 nodeIndex, string_view name, string_view text )
    {
        MaterialGraphNodeDef& node    = _graph._listNode[nodeIndex];
        const string          written = MaterialGraphViewModelInternal::isAssetValue( *_pTypes, node, name ) ? AssetIndex::makeIndexedReferenceText( text ) : string{ text };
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
        recordEdit( "Edit Material Graph Value" );
    }

    void MaterialGraphViewModel::setAssetPath( uint32 nodeIndex, string_view path )
    {
        if ( MaterialGraphViewModelInternal::assignAsset( *_pTypes, _graph._listNode[nodeIndex], path ) == false )
            return; // 종류가 다른 에셋이다 — 칸이 이유를 남겼다
        rebuildNodePins( nodeIndex );
        recordEdit( "Edit Material Graph Asset" );
    }

    void MaterialGraphViewModel::refreshCompile( string_view documentPath )
    {
        applyChangedSources();
        if ( isCompiling() == false )
            return;
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.materialGraph.compile" ); // 끝난 결과를 받고 사본을 워커에 넘긴다
        if ( _bCompileRunning == SW_TRUE )
        {
            MaterialGraphCompileResult result;
            const AsyncLoadState       state = _compileJob.take( result );
            if ( state == AsyncLoadState::Pending )
                return;
            _bCompileRunning = SW_FALSE;
            if ( state == AsyncLoadState::Ready )
                applyCompileResult( std::move( result ) );
        }
        if ( _bCompileDirty == SW_FALSE )
            return;
        _bCompileDirty = SW_FALSE;
        _bSubgraph     = MaterialGraphCompileResult::isSubgraph( _graph, *_pTypes ) ? SW_TRUE : SW_FALSE;
        if ( _bSubgraph == SW_TRUE )
        {
            applyCompileResult( MaterialGraphCompileResult{} ); // 혼자 머티리얼이 되지 않는다 — 쓰는 그래프를 컴파일할 때 함께 검사된다
            return;
        }
        _bCompileRunning = SW_TRUE;
        _compileJob.start<&MaterialGraphViewModelInternal::compileGraph>( "MaterialGraphCompile", MaterialGraphCompileInput{ _pTypes, _graph, string{ documentPath } } );
        // 결정적 실행은 문제 목록과 미리보기가 바뀌는 프레임이 워커 속도에 달리지 않게 이 자리에서 기다린다.
        MaterialGraphCompileResult result;
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() && _compileJob.waitAndTake( result ) == AsyncLoadState::Ready )
        {
            _bCompileRunning = SW_FALSE;
            applyCompileResult( std::move( result ) );
        }
    }

    void MaterialGraphViewModel::applyCompileResult( MaterialGraphCompileResult&& result )
    {
        _result        = std::move( result );
        _bPreviewDirty = SW_TRUE;
        // 컴파일하는 사이 지운 노드의 문제는 이름으로 찾지 못해 빠진다.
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
        _previewShaderPath.clear();
        _bPreviewDirty = SW_TRUE;
    }

    void MaterialGraphViewModel::refreshPreview( Scene* pScene, string_view documentPath )
    {
        if ( _previewFramesLeft > 0 )
            --_previewFramesLeft;
        if ( pScene == nullptr || documentPath.empty() )
            return;
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.materialGraph.preview" ); // 다 쓴 파일을 구에 걸고 새 내용을 워커에 넘긴다
        MaterialGraphPreviewFiles files;
        const AsyncLoadState      written = _previewJob.take( files );
        if ( written == AsyncLoadState::Ready )
            applyPreviewFiles( *pScene, documentPath, files );
        const bool bWaiting = _bPreviewDirty == SW_FALSE || _previewFramesLeft > 0;
        if ( bWaiting || written == AsyncLoadState::Pending )
            return;
        _bPreviewDirty       = SW_FALSE;
        const bool bCompiled = _result._listIssue.empty() && _result._hlsl.empty() == false;
        if ( bCompiled == false )
            return; // 다음 컴파일 결과가 다시 켠다. 쓰지 않았으므로 간격도 세지 않는다
        _previewFramesLeft = kPreviewIntervalFrames;
        _previewJob.start<&MaterialGraphViewModelInternal::writePreview>( "MaterialGraphPreview",
                                                                          MaterialGraphPreviewInput{ &editor::EditorSubsystem::getSubsystem<AssetPaths>(), string{ documentPath }, _result } );
        // 결정적 실행은 구가 바뀌는 프레임이 디스크 속도에 달리지 않게 이 자리에서 기다린다.
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() && _previewJob.waitAndTake( files ) == AsyncLoadState::Ready )
            applyPreviewFiles( *pScene, documentPath, files );
    }

    void MaterialGraphViewModel::applyPreviewFiles( Scene& scene, string_view documentPath, const MaterialGraphPreviewFiles& files )
    {
        if ( files._materialPath.empty() )
            return; // 쓰기가 오류를 남겼다 — 앞 그림을 그대로 둔다
        // 다른 문서를 여는 사이에 끝난 것도 파일은 바뀌었다 — 캐시가 든 옛 판을 그 문서로 돌아왔을 때 그리지 않게 다시 읽힌다. 캐시에 없으면 아무 일도 하지 않는다.
        // 워커가 셰이더를 짓는 동안과 실패한 뒤에는 이전 판을 그린다.
        if ( files._writtenCount > 0 )
            editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().requestReload( AssetID{ files._materialPath } );
        if ( files._graphID != documentPath )
            return;
        _previewShaderPath = files._shaderPath;
        _preview.syncPreviewSubject( &scene, files._materialPath );
    }

    optional<string> MaterialGraphViewModel::findPreviewCompileFailure() const
    {
        if ( _previewShaderPath.empty() )
            return nullopt;
        return editor::EditorSubsystem::getSubsystem<ShaderCacheSubsystem>().findCompileFailure( _previewShaderPath );
    }
} // namespace sw::editor
