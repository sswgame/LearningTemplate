#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorNodeGraphRules.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/EditorPropertyGrid.h"
#include "Editor/Panels/AudioGraph/Model/AudioGraphEditUtil.h"
#include "Editor/Panels/AudioGraph/Model/AudioGraphViewModel.h"

#include "Engine/Audio/AudioClipData.h"
#include "Engine/Audio/Graph/AudioGraph.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Reflection/TypeInfo.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace sw
{
    struct PropertyInfo;
} // namespace sw

namespace sw::editor
{
    struct EditorGraphPinInfo;

    /**
     * @class AudioGraphPanel
     * @brief 언리얼 MetaSounds 편집기의 자리입니다. 왼쪽 캔버스가 노드를 놓고 잇고(오른쪽 클릭으로 노드 넣기, Delete 로 지우기), 오른쪽이 그래프 설정과 고른 노드의 값을 고칩니다.
     * @details 캔버스와 그리드는 같은 사본(`AudioGraphViewModel::editGraph`)을 고친다. 연결의 기준은 받는 노드의 입력 목록이고 캔버스 링크는 그것을 그린 것이다(`AudioGraphEditUtil`).
     *          노드 위치는 데이터(`_editorPosition`)에 실린다. "저장" 은 검사를 통과할 때만 쓴다(`AudioGraphDef::saveToAsset`). 엔진이 이미 읽은 그래프는 저장한 파일을
     *          에셋 핫 리로드(`AudioSubsystem::reloadDataFile` → `AudioClipCache::reloadClip`)가 다시 굳히고, 재생 중인 소리는 옛 그래프로 끝난다.
     *          "미리 듣기" 는 저장된 파일을 2D 로 한 번 낸다(`AudioEngine::playClip`, 버스 `ui`).
     */
    class AudioGraphPanel final : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "audiograph";
        /** @brief 처음 패널 크기를 정하는 글 칸 수입니다(폭 · 높이). */
        static constexpr float32 kInitialTextWidth  = 147.0f;
        static constexpr float32 kInitialTextHeight = 34.0f;

        AudioGraphPanel();

        const utf8*      getPanelTitle() const override { return "Audio Graph"; }
        EditorTextExtent getInitialPanelSize() const override { return EditorTextExtent::ofText( kInitialTextWidth, kInitialTextHeight ); }
        /** @brief 검사를 통과하면 연 문서에 씁니다. 실패하면 쓰지 않고 false 입니다(사본은 남는다). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

    protected:
        void drawDocumentContent() override;
        /** @brief 소리 종류 중 `*.audiograph.xml` 만 문서로 받습니다(클립은 이 창의 문서가 아니다). */
        bool                canAcceptDocumentPath( string_view assetPath ) const override;
        ToolAssetLoadResult loadDocument() override;
        string              captureDocumentText() const override { return _model.captureText(); }
        void                applyDocumentText( string_view text ) override;

    private:
        /** @brief 저장 · 미리 듣기 · 멈춤 단추입니다. */
        void drawToolbar();
        /** @brief 노드 · 핀 · 링크를 그리고 잇기 · 넣기 · 지우기 · 옮기기를 모델에 반영합니다. */
        void drawCanvas( float32 canvasWidth );
        /** @brief 노드 하나의 몸(이름 · 종류 · 출력 표시)과 핀입니다. */
        void drawCanvasNode( uint32 nodeIndex );
        /** @brief 캔버스에서 지운 링크 · 노드 id 를 모두 모은 뒤 모델이 지우게 합니다. */
        void applyCanvasDeletions();
        /** @brief 캔버스 단축키 복사 · 잘라내기 · 붙여 넣기 · 복제를 모델에 반영합니다(지우기 처리보다 먼저 — 잘라내기는 지우기 요청을 낸다). */
        void handleEditCommands();
        /** @brief 그래프 설정(출력 · 길이)과 고른 노드의 그리드, 처리 순서입니다. */
        void drawInspector();
        /** @brief 캔버스 프레임워크가 묻는 핀 정보입니다. 모르는 핀이면 false 입니다. */
        [[nodiscard]] bool findGraphPin( int32 pinID, EditorGraphPinInfo& outInfo );
        /** @brief 속성 그리드가 사본을 고쳤다는 알림입니다. */
        void onGraphEdited( const PropertyInfo& prop );

    private:
        AudioGraphViewModel _model;
        EditorNodeGraph     _nodeGraph; ///< 캔버스
        EditorPropertyGrid  _graphGrid; ///< 그래프 설정(출력 · 길이)의 그리드
        EditorPropertyGrid  _nodeGrid;  ///< 고른 노드의 그리드
        EditorGraphRemoval  _removal;   ///< 이번 프레임에 캔버스가 지운 것(멤버로 두어 프레임마다 할당하지 않는다)
    };

    namespace
    {
        struct AudioGraphPanelInternal
        {
            /// @brief 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다.
            static constexpr string_view kClipboardKind = "AudioGraph";
            /** @brief 핀 타입 하나(소리 신호)만 쓴다 — 어느 출력이든 어느 입력에 이을 수 있다. */
            static constexpr uint32 kSignalPinType = 0;
            /** @brief 캔버스가 차지하는 폭의 비율입니다(나머지는 인스펙터). */
            static constexpr float32 kCanvasWidthRatio = 0.66f;
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    namespace ed = ax::NodeEditor;

    AudioGraphPanel::AudioGraphPanel()
        : EditorDocumentPanel( EditorAssetType{ AudioClipData::kAssetType }, false )
        , _model{}
        , _nodeGraph{}
        , _graphGrid{}
        , _nodeGrid{}
        , _removal{}
    {
        _model.bindDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
        _nodeGraph.setCommentsEnabled( true );                        // 주석 상자는 그래프 파일에 실린다(`AudioGraphDef::_listComment`)
    }

    bool AudioGraphPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return StringUtil::endsWith( assetPath, AudioGraphDef::kExtension );
    }

    ToolAssetLoadResult AudioGraphPanel::loadDocument()
    {
        const string path = acceptDocumentToLoad();
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        // 새 그래프(없는 파일)를 만드는 길은 없다 — 고를 수 있는 것은 있는 파일뿐이라 읽지 못하면 망가진 파일이다(저장을 막는다).
        if ( _model.load( path ) == false )
            return ToolAssetLoadResult::Malformed;
        _nodeGraph.requestContentFit();
        return ToolAssetLoadResult::Loaded;
    }

    void AudioGraphPanel::applyDocumentText( string_view text )
    {
        _model.restore( text );
        _nodeGraph.requestContentFit(); // 되돌린 위치를 캔버스에 다시 넣는다
    }

    bool AudioGraphPanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> diskPath = getDocumentDiskPath();
        return diskPath.has_value() && _model.saveDocument( writer, *diskPath );
    }

    void AudioGraphPanel::onGraphEdited( const PropertyInfo& /*prop*/ )
    {
        _model.markEdited();
    }

    bool AudioGraphPanel::findGraphPin( int32 pinID, EditorGraphPinInfo& outInfo )
    {
        bool bInput = false;
        if ( _model.tryDecodePin( pinID, bInput ) == false )
            return false;
        outInfo._type   = AudioGraphPanelInternal::kSignalPinType;
        outInfo._bInput = bInput;
        return true;
    }

    void AudioGraphPanel::drawToolbar()
    {
        ImGui::BeginDisabled( isDocumentDirty() == false || canSaveDocument() == false );
        if ( ImGui::Button( SW_LOCKEY( "EditorAudioGraph", "Save" ) ) )
            (void)saveDocumentAndClearDirty(); // 검사 실패는 그래프 저장이 오류로 알린다
        ImGui::EndDisabled();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioGraph", "SaveTip" ) );

        const bool bAudioReady = AudioGraphViewModel::isPreviewAudioReady();
        _model.refreshPreview();
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorAudioGraph", "Preview" ) ) );
        ImGui::BeginDisabled( bAudioReady == false || isDocumentDirty() );
        if ( ImGui::Button( SW_LOCKEY( "EditorAudioGraph", "Preview" ) ) )
            _model.playPreview( hashed_string( getLoadedAssetPath() ) );
        ImGui::EndDisabled();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioGraph", "PreviewTip" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorAudioGraph", "StopPreview" ) ) );
        ImGui::BeginDisabled( bAudioReady == false || _model.isPreviewPlaying() == false );
        if ( ImGui::Button( SW_LOCKEY( "EditorAudioGraph", "StopPreview" ) ) )
            _model.stopPreview();
        ImGui::EndDisabled();
        if ( isDocumentDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioGraph", "Unsaved" ) );
        }
    }

    void AudioGraphPanel::drawCanvasNode( uint32 nodeIndex )
    {
        const AudioGraphDef&          graph    = _model.getGraph();
        const AudioGraphNodeDef&      node     = graph._listNode[nodeIndex];
        const AudioGraphNodeKindInfo& typeInfo = AudioGraphRegistry::getNodeType( node._type );
        const int32                   nodeID   = AudioGraphEditUtil::makeNodeID( nodeIndex );
        _nodeGraph.beginNode( nodeID );
        ImGui::TextUnformatted( node._name.c_str() );
        ImGui::TextDisabled( "%s%s", typeInfo._pName, node._name == graph._output ? "  [OUT]" : "" );
        if ( typeInfo._bSource == false )
        {
            _nodeGraph.beginPin( AudioGraphEditUtil::makeInputPinID( nodeIndex ), true );
            _nodeGraph.drawPinIcon( AudioGraphPanelInternal::kSignalPinType, node._listInput.empty() == false );
            _nodeGraph.endPin();
            ImGui::SameLine();
        }
        _nodeGraph.beginPin( AudioGraphEditUtil::makeOutputPinID( nodeIndex ), false );
        _nodeGraph.drawPinIcon( AudioGraphPanelInternal::kSignalPinType, true );
        _nodeGraph.endPin();
        _nodeGraph.endNode();

        const bool bPlaceNow = _nodeGraph.needsContentFit() || _model.isPlacingNode( nodeIndex );
        if ( bPlaceNow )
            ed::SetNodePosition( EditorNodeGraphID::toNodeID( nodeID ), ImVec2( node._editorPosition._x, node._editorPosition._y ) );
    }

    void AudioGraphPanel::handleEditCommands()
    {
        // Ctrl+C · X · V · D — 문서 그래프 패널과 같은 단축키 · 복사 버퍼다. 복사 버퍼에는 노드 이름을 둔다(지우면 번호가 당겨진다).
        vector<int32>                listNodeID;
        float2                       pastePosition{};
        const EditorGraphEditCommand command = _nodeGraph.queryEditCommand( listNodeID, pastePosition );
        if ( command == EditorGraphEditCommand::None )
            return;
        vector<hashed_string> listName;
        if ( command == EditorGraphEditCommand::Paste )
        {
            string text;
            if ( EditorNodeGraph::readClipboard( AudioGraphPanelInternal::kClipboardKind, text ) == false )
                return;
            bool   bCorner = false;
            float2 corner{};
            for ( const string_view token : StringUtil::split( text, "," ) )
            {
                const optional<uint32> index = _model.getGraph().findNodeIndex( hashed_string( token ) );
                if ( index.has_value() == false )
                    continue; // 복사한 뒤 지운 노드
                const float2& position = _model.getGraph()._listNode[*index]._editorPosition;
                corner                 = bCorner ? float2{ MathUtil::min( corner._x, position._x ), MathUtil::min( corner._y, position._y ) } : position;
                bCorner                = true;
                listName.push_back( hashed_string( token ) );
            }
            (void)_model.duplicateNodes( listName, pastePosition - corner ); // 노드 수 한도면 모자란 만큼 넣지 않는다
            return;
        }
        _model.collectNodeNames( listNodeID, listName );
        if ( command == EditorGraphEditCommand::Duplicate )
        {
            (void)_model.duplicateNodes( listName, float2{ EditorNodeGraph::kDuplicateOffset, EditorNodeGraph::kDuplicateOffset } );
            return;
        }
        string text;
        for ( const hashed_string& name : listName )
        {
            text += text.empty() ? "" : ",";
            text += name.c_str();
        }
        EditorNodeGraph::storeClipboard( AudioGraphPanelInternal::kClipboardKind, std::move( text ) );
        if ( command != EditorGraphEditCommand::Cut )
            return;
        for ( const int32 nodeID : listNodeID )
        {
            _nodeGraph.requestNodeDeletion( nodeID ); // 지우기는 applyCanvasDeletions 가 같은 프레임에 받는다
        }
    }

    void AudioGraphPanel::applyCanvasDeletions()
    {
        // 캔버스가 지운 id 를 모두 모은 뒤에 모델이 지운다. 버퍼는 멤버로 두어 프레임마다 할당하지 않는다.
        _nodeGraph.collectRemovals( _removal );
        if ( EditorNodeGraph::removeComments( _model.editGraph()._listComment, _removal._listCommentID ) )
            _model.markCommentsEdited( EditorGraphCommentEdit::Delete );
        _model.applyDeletions( _removal._listLinkID, _removal._listNodeID );
    }

    void AudioGraphPanel::drawCanvas( float32 canvasWidth )
    {
        ImGui::BeginChild( "##AudioGraphCanvasRegion", ImVec2{ canvasWidth, 0.0f }, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
        if ( _nodeGraph.beginCanvas( "AudioGraphCanvas", EditorPaths::kAudioGraphCanvasFileName, "audioGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EditorAudioGraph", "CanvasFailed" ) );
            ImGui::EndChild();
            return;
        }
        ed::SetCurrentEditor( _nodeGraph.getContext() );
        _model.beginCanvasFrame();

        // 주석 상자는 노드보다 먼저 그린다(상자가 노드 뒤에 깔린다). 보기 막대의 주석 단추가 낸 요청이면 새 상자를 더한다.
        vector<GraphCommentBox>& listComment = _model.editGraph()._listComment;
        if ( _nodeGraph.drawComments( listComment, _nodeGraph.needsContentFit() ) )
            _model.markCommentsEdited( EditorGraphCommentEdit::Rename );
        if ( _nodeGraph.addRequestedComment( listComment ) )
            _model.markCommentsEdited( EditorGraphCommentEdit::Add );

        const AudioGraphDef& graph     = _model.getGraph();
        const uint32         nodeCount = static_cast<uint32>( graph._listNode.size() );
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            drawCanvasNode( nodeIndex );
        }
        // 링크는 받는 노드의 입력 목록을 그린 것이다(링크 표를 따로 두지 않는다).
        for ( uint32 readerIndex = 0; readerIndex < nodeCount; ++readerIndex )
        {
            const vector<hashed_string>& listInput = graph._listNode[readerIndex]._listInput;
            for ( uint32 inputSlot = 0; inputSlot < listInput.size(); ++inputSlot )
            {
                const optional<uint32> fromIndex = graph.findNodeIndex( listInput[inputSlot] );
                if ( fromIndex.has_value() == false )
                    continue; // 없는 노드를 가리키는 입력 — 검사가 저장을 막고 그리드에서 고친다
                ed::Link( EditorNodeGraphID::toLinkID( AudioGraphEditUtil::makeLinkID( readerIndex, inputSlot ) ), EditorNodeGraphID::toPinID( AudioGraphEditUtil::makeOutputPinID( *fromIndex ) ),
                          EditorNodeGraphID::toPinID( AudioGraphEditUtil::makeInputPinID( readerIndex ) ) );
            }
        }

        // 새 링크: 방향 판정 · 거절 표시는 프레임워크가 하고, 소스 입력 · 겹침 · 고리는 모델 규칙이 거절한다.
        int32 fromPin{ 0 };
        int32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( int32, EditorGraphPinInfo& )>, &AudioGraphPanel::findGraphPin, this ), fromPin, toPin ) )
            (void)_model.connectPins( fromPin, toPin ); // 규칙이 거절한 링크는 그리지 않는다

        // 빈 곳 오른쪽 클릭: 노드 종류 검색. 고른 노드는 그 자리에 놓는다.
        vector<EditorGraphNodeKind> listKind;
        for ( uint32 typeIndex = 0; typeIndex <= static_cast<uint32>( AudioGraphNodeKind::Gain ); ++typeIndex )
        {
            const AudioGraphNodeKindInfo& typeInfo = AudioGraphRegistry::getNodeType( static_cast<AudioGraphNodeKind>( typeIndex ) );
            listKind.push_back( EditorGraphNodeKind{ typeInfo._pName, typeInfo._bSource ? "Sources" : "Processors", typeIndex } );
        }
        uint32 kindID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( listKind, kindID, canvasPosition ) )
            (void)_model.addNode( static_cast<AudioGraphNodeKind>( kindID ), canvasPosition ); // 노드 수 한도면 넣지 않는다

        handleEditCommands();
        applyCanvasDeletions();

        // 끌어서 옮긴 노드의 위치를 데이터에 싣는다(맞추기 프레임은 데이터를 캔버스에 넣는 쪽이라 건너뛴다).
        // 지우기 뒤라 노드 수를 다시 읽는다.
        if ( _nodeGraph.needsContentFit() == false )
        {
            const uint32 movedNodeCount = static_cast<uint32>( graph._listNode.size() );
            for ( uint32 nodeIndex = 0; nodeIndex < movedNodeCount; ++nodeIndex )
            {
                float2 position{};
                if ( _nodeGraph.findDrawnNodePosition( AudioGraphEditUtil::makeNodeID( nodeIndex ), position ) )
                    _model.recordNodePosition( nodeIndex, position );
            }
            if ( _nodeGraph.syncCommentLayout( _model.editGraph()._listComment ) )
                _model.markCommentsEdited( EditorGraphCommentEdit::Move );
        }

        int32 selectedNodeID{ 0 };
        if ( _nodeGraph.findSelectedNode( selectedNodeID ) )
            _model.selectNodeByID( selectedNodeID );

        _nodeGraph.finishCanvas( static_cast<uint32>( graph._listNode.size() ) );
        ed::SetCurrentEditor( nullptr );
        ImGui::EndChild();
    }

    void AudioGraphPanel::drawInspector()
    {
        ImGui::BeginChild( "##AudioGraphInspector", ImVec2{ 0.0f, 0.0f }, ImGuiChildFlags_Borders );
        const Delegate<void( const PropertyInfo& )> onEdited = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &AudioGraphPanel::onGraphEdited, this );

        // 그래프 설정(출력 · 길이). 노드는 캔버스와 아래 노드 그리드가 고친다.
        EditorPropertyGridTarget graphTarget{};
        graphTarget._pInstance = &_model.editGraph();
        graphTarget._pType     = AudioGraphDef::StaticType();
        graphTarget._onEdited  = onEdited;
        ImGui::PushID( "##AudioGraphSettings" );
        _graphGrid.drawProperties( graphTarget, nullptr, { hashed_string( "_listNode" ) } );
        ImGui::PopID();

        if ( AudioGraphNodeDef* pNode = _model.editSelectedNode(); pNode != nullptr )
        {
            ImGui::SeparatorText( pNode->_name.c_str() );
            if ( ImGui::Button( SW_LOCKEY( "EditorAudioGraph", "SetOutput" ) ) )
                _model.setSelectedAsOutput();
            // 이름을 고치면 다른 노드의 입력 · 그래프 출력도 같은 이름을 따라간다(이름이 연결의 기준이다).
            const hashed_string      previousName = pNode->_name;
            EditorPropertyGridTarget nodeTarget{};
            nodeTarget._pInstance = pNode;
            nodeTarget._pType     = AudioGraphNodeDef::StaticType();
            nodeTarget._onEdited  = onEdited;
            ImGui::PushID( "##AudioGraphNode" );
            _nodeGrid.drawProperties( nodeTarget, nullptr, { hashed_string( "_editorPosition" ) } );
            ImGui::PopID();
            _model.followSelectedRename( previousName );
        }
        else
        {
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioGraph", "SelectNodeHint" ) );
        }

        if ( ImGui::CollapsingHeader( SW_LOCKEY( "EditorAudioGraph", "ProcessingOrder" ) ) )
        {
            if ( _model.refreshProcessingOrder() == false )
                EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioGraph", "BrokenLinks" ) );
            else
            {
                const AudioGraphDef& graph = _model.getGraph();
                for ( const uint32 nodeIndex : _model.getProcessingOrder() )
                {
                    ImGui::TextUnformatted( graph._listNode[nodeIndex]._name.c_str() );
                }
            }
        }
        ImGui::EndChild();
    }

    void AudioGraphPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawDocumentOpenBar( kPanelID );
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioGraph", "NoGraph" ) );
            return;
        }
        drawToolbar();
        const float32 canvasWidth = ImGui::GetContentRegionAvail().x * AudioGraphPanelInternal::kCanvasWidthRatio;
        drawCanvas( canvasWidth );
        ImGui::SameLine();
        drawInspector();
        // 이번 그리기에서 캔버스 · 그리드가 고친 일을 문서 기반에 넘긴다 — 되돌리기 단계와 dirty 가 여기서 선다.
        _model.publishEdit();
    }

    SW_EDITOR_PANEL( AudioGraphPanel, AudioGraphPanel::kPanelID, EditorPanelCategory::Tool, 2102 );
    SW_EDITOR_PANEL_OPEN_COMMAND( AudioGraphOpen, "window.audioGraph", AudioGraphPanel );
} // namespace sw::editor
