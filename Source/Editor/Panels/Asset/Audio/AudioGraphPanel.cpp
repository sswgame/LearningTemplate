#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Asset/Audio/Model/AudioGraphViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Widget/EditorNodeGraph.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Graph/AudioGraph.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/TypeInfo.h"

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
     * @details 캔버스와 그리드는 같은 사본(`AudioGraphViewModel::editGraph`)을 고친다. 연결의 기준은 받는 노드의 입력 목록이고 캔버스 링크는 그것을 그린 것이다(`AudioGraphViewModel`).
     *          노드 위치는 데이터(`_editorPosition`)에 실린다. "저장" 은 검사를 통과할 때만 쓴다(`AudioGraphDef::saveToAsset`). 엔진이 이미 읽은 그래프는 저장한 파일을
     *          에셋 핫 리로드(`AudioReloadAdapter` → `AudioClipCache::reloadClip`)가 다시 굳히고, 재생 중인 소리는 옛 그래프로 끝난다.
     *          "미리 듣기" 는 저장된 파일을 2D 로 한 번 낸다(`AudioEngine::playClip`, 버스 `ui`).
     *          캔버스는 그래프 문서 기반(`EditorGraphDocumentPanel`)이 들고, 그래프와 편집은 모델(`AudioGraphViewModel`)이 든다.
     */
    class AudioGraphPanel final : public EditorModelDocumentPanel<AudioGraphViewModel, EditorGraphDocumentPanel>
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 147.0f, 34.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        /// @brief 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다.
        static constexpr string_view kClipboardType = "AudioGraph";
        /** @brief 핀 타입 하나(소리 신호)만 쓴다 — 어느 출력이든 어느 입력에 이을 수 있다. */
        static constexpr uint32 kSignalPinType = 0;

    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "audiograph";

        AudioGraphPanel();

        const utf8* getPanelTitle() const override { return "Audio Graph"; }

    protected:
        void drawDocumentContent() override;
        /** @brief 소리 종류 중 `*.audiograph.xml` 만 문서로 받습니다(클립은 이 창의 문서가 아니다). */
        bool               canAcceptDocumentPath( string_view assetPath ) const override;
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

        /** @brief 검사를 통과하면 연 문서에 씁니다. 실패하면 쓰지 않고 false 입니다(사본은 남는다). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

    private:
        /** @brief 저장 · 미리 듣기 · 멈춤 단추입니다. */
        void drawToolbar();
        /** @brief 노드 · 핀 · 링크를 그리고 잇기 · 넣기 · 지우기 · 옮기기를 모델에 반영합니다. */
        void drawCanvas( float32 canvasWidth );
        /** @brief 노드 하나의 몸(이름 · 종류 · 출력 표시)과 핀입니다. */
        void drawCanvasNode( uint32 nodeIndex );
        /** @brief 그래프 설정(출력 · 길이)과 고른 노드의 그리드, 처리 순서입니다. */
        void drawInspector();
        /** @brief 노드 검색 팝업의 종류 표(소스 · 처리기)를 채웁니다. 팝업이 열린 프레임에만 불린다. */
        static void collectAddTypes( vector<EditorGraphNodeType>& outListType );
        /** @brief 캔버스 프레임워크가 묻는 핀 정보입니다. 모르는 핀이면 false 입니다. */
        [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo );
        /** @brief 속성 그리드가 사본을 고쳤다는 알림입니다. */
        void onGraphEdited( const PropertyInfo& prop );

    private:
        ReadResult loadDocument( string_view path ) override;

    private:
        EditorPropertyGrid _graphGrid; ///< 그래프 설정(출력 · 길이)의 그리드
        EditorPropertyGrid _nodeGrid;  ///< 고른 노드의 그리드
    };

    namespace ed = ax::NodeEditor;

    AudioGraphPanel::AudioGraphPanel()
        : EditorModelDocumentPanel{ EditorAssetType{ AudioClipData::kAssetType }, &ed::SetCurrentEditor, EditorDocumentLoadPolicy::OnFocus, kInitialSize }
        , _graphGrid{}
        , _nodeGrid{}
    {
        _nodeGraph.setCommentsEnabled( true ); // 주석 상자는 그래프 파일에 실린다(`AudioGraphDef::_listComment`)
    }

    bool AudioGraphPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, AudioGraphDef::kAssetType );
    }

    ReadResult AudioGraphPanel::loadDocument( string_view path )
    {
        // 새 그래프(없는 파일)를 만드는 길은 없다. 고를 수 있는 것은 있는 파일뿐이라 읽지 못하면 망가진 파일이다(저장을 막는다).
        const ReadResult result = EditorModelDocumentPanel::loadDocument( path );
        if ( result == ReadResult::Read )
            _nodeGraph.requestContentFit();
        return result;
    }

    bool AudioGraphPanel::applyDocumentText( string_view text )
    {
        if ( EditorModelDocumentPanel::applyDocumentText( text ) == false )
            return false;
        _nodeGraph.requestContentFit(); // 되돌린 위치를 캔버스에 다시 넣는다
        return true;
    }

    bool AudioGraphPanel::saveDocument( AssetWriter& writer )
    {
        return saveModelDocument( _model, writer );
    }

    void AudioGraphPanel::onGraphEdited( const PropertyInfo& /*prop*/ )
    {
        _model.markEdited();
    }

    bool AudioGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo )
    {
        bool bInput = false;
        if ( _model.tryDecodePin( pinID, bInput ) == false )
            return false;
        outInfo._type   = kSignalPinType;
        outInfo._bInput = bInput;
        return true;
    }

    void AudioGraphPanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        outListType.clear();
        for ( const AudioGraphNodeType type : EnumRange<AudioGraphNodeType>{} )
        {
            const AudioGraphRegistry::NodeTypeInfo& typeInfo = AudioGraphRegistry::getNodeType( type );
            outListType.push_back( EditorGraphNodeType{ typeInfo._pName, typeInfo._bSource ? "Sources" : "Processors", static_cast<uint32>( type ) } );
        }
    }

    void AudioGraphPanel::drawToolbar()
    {
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( isDocumentDirty() == false || canSaveDocument() == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, kPanelID, SW_LOCKEY( "EditorAudioGraph", "SaveTip" ) ); // 검사 실패는 그래프 저장이 오류로 알린다
        }

        const bool bAudioReady = AudioGraphViewModel::isPreviewAudioReady();
        _model.refreshPreview();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bAudioReady == false || isDocumentDirty() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EditorAudioGraph", "Preview" ), SW_LOCKEY( "EditorAudioGraph", "PreviewTip" ) ) ) )
                _model.playPreview( hashed_string( getLoadedAssetPath() ) );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bAudioReady == false || _model.isPreviewPlaying() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioGraph", "StopPreview" ) } ) )
                _model.stopPreview();
        }
        if ( isDocumentDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioGraph", "Unsaved" ) );
        }
    }

    void AudioGraphPanel::drawCanvasNode( uint32 nodeIndex )
    {
        const AudioGraphDef&                    graph    = _model.getGraph();
        const AudioGraphNodeDef&                node     = graph._listNode[nodeIndex];
        const AudioGraphRegistry::NodeTypeInfo& typeInfo = AudioGraphRegistry::getNodeType( node._type );
        _nodeGraph.placeModelNode( _model, nodeIndex );
        _nodeGraph.beginNode( _model.makeNodeID( nodeIndex ) );
        ImGui::TextUnformatted( node._name.c_str() );
        ImGui::TextDisabled( "%s%s", typeInfo._pName, node._name == graph._output ? "  [OUT]" : "" );
        if ( typeInfo._bSource == false )
        {
            _nodeGraph.beginPin( _model.makeInputPinID( nodeIndex ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( kSignalPinType, node._listInput.empty() == false );
            _nodeGraph.endPin();
            ImGui::SameLine();
        }
        _nodeGraph.beginPin( _model.makeOutputPinID( nodeIndex ), EditorPinType::Output );
        _nodeGraph.drawPinIcon( kSignalPinType, true );
        _nodeGraph.endPin();
        _nodeGraph.endNode();
    }

    void AudioGraphPanel::drawCanvas( float32 canvasWidth )
    {
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##AudioGraphCanvasRegion", EditorSize{ EditorWidth::measured( canvasWidth ), EditorHeight::inherit() }, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
        if ( _nodeGraph.beginCanvas( "AudioGraphCanvas", "audioGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EditorAudioGraph", "CanvasFailed" ) );
            return;
        }
        _nodeGraph.beginModelGraph( _model ); // 주석 상자는 노드보다 먼저 그린다(상자가 노드 뒤에 깔린다)

        const AudioGraphDef& graph     = _model.getGraph();
        const uint32         nodeCount = _model.getNodeCount();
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
                ed::Link( EditorNodeGraphID::toLinkID( _model.makeLinkID( readerIndex, inputSlot ) ), EditorNodeGraphID::toPinID( _model.makeOutputPinID( *fromIndex ) ),
                          EditorNodeGraphID::toPinID( _model.makeInputPinID( readerIndex ) ) );
            }
        }

        // 새 링크: 방향 판정 · 거절 표시는 프레임워크가 하고, 소스 입력 · 겹침 · 고리는 모델 규칙이 거절한다.
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &AudioGraphPanel::tryGetGraphPin, this ), fromPin, toPin ) )
            (void)_model.connectPins( fromPin, toPin ); // 규칙이 거절한 링크는 그리지 않는다

        // 빈 곳 오른쪽 클릭: 노드 종류 검색. 고른 노드는 그 자리에 놓는다. 종류 표는 팝업이 열린 프레임에만 짓는다.
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeTypesDelegate, &AudioGraphPanel::collectAddTypes ), typeID, canvasPosition ) )
            (void)_model.addNode( static_cast<AudioGraphNodeType>( typeID ), canvasPosition ); // 노드 수 한도면 넣지 않는다

        _nodeGraph.processEditCommands( kClipboardType, _model );
        _nodeGraph.applyModelRemovals( _model );
        _nodeGraph.syncModelLayout( _model );
        _nodeGraph.followModelSelection( _model );
        _nodeGraph.finishCanvas( _model.getNodeCount() );
    }

    void AudioGraphPanel::drawInspector()
    {
        const ScopedEditorChild                     childScope = EditorWidgets::beginChild( "##AudioGraphInspector", EditorSize::inherit(), ImGuiChildFlags_Borders );
        const Delegate<void( const PropertyInfo& )> onEdited   = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &AudioGraphPanel::onGraphEdited, this );

        // 그래프 설정(출력 · 길이). 노드는 캔버스와 아래 노드 그리드가 고친다.
        EditorPropertyGridTarget graphTarget{};
        graphTarget._pInstance = &_model.editGraph();
        graphTarget._pType     = AudioGraphDef::StaticType();
        graphTarget._onEdited  = onEdited;
        {
            const ScopedEditorID idScope( "##AudioGraphSettings" );
            _graphGrid.drawProperties( graphTarget, nullptr, {} );
        }

        AudioGraphNodeDef* pNode = _model.editSelectedNode();
        if ( pNode != nullptr )
        {
            ImGui::SeparatorText( pNode->_name.c_str() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioGraph", "SetOutput" ) } ) )
                _model.setSelectedAsOutput();
            // 이름을 고치면 다른 노드의 입력 · 그래프 출력도 같은 이름을 따라간다(이름이 연결의 기준이다).
            const hashed_string      previousName = pNode->_name;
            EditorPropertyGridTarget nodeTarget{};
            nodeTarget._pInstance = pNode;
            nodeTarget._pType     = AudioGraphNodeDef::StaticType();
            nodeTarget._onEdited  = onEdited;
            {
                const ScopedEditorID idScope( "##AudioGraphNode" );
                _nodeGrid.drawProperties( nodeTarget, nullptr, {} );
            }
            _model.followSelectedRename( previousName );
        }
        else
        {
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioGraph", "SelectNodeHint" ) );
        }

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EditorAudioGraph", "ProcessingOrder" ) } ) )
        {
            if ( _model.refreshProcessingOrder() == false )
            {
                EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioGraph", "BrokenLinks" ) );
            }
            else
            {
                const AudioGraphDef& graph = _model.getGraph();
                for ( const uint32 nodeIndex : _model.getProcessingOrder() )
                {
                    ImGui::TextUnformatted( graph._listNode[nodeIndex]._name.c_str() );
                }
            }
        }
    }

    void AudioGraphPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawDocumentOpenBar( kPanelID );
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
        {
            drawEmptyState( SW_LOCKEY( "EditorAudioGraph", "NoGraph" ) );
            return;
        }
        drawToolbar();
        const float32 canvasWidth = ImGui::GetContentRegionAvail().x * EditorNodeGraph::kSplitCanvasWidthRatio;
        drawCanvas( canvasWidth );
        ImGui::SameLine();
        drawInspector();
        // 이번 그리기에서 캔버스 · 그리드가 고친 일을 문서 기반에 넘긴다 — 되돌리기 단계와 dirty 가 여기서 선다.
        _model.publishEdit();
    }

    SW_EDITOR_PANEL( AudioGraphPanel, AudioGraphPanel::kPanelID, EditorPanelCategory::Tool, AudioGraph );
    SW_EDITOR_REGISTER( EditorCommandRegistration, AudioGraphOpen,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<AudioGraphPanel>>(
                            "window.audioGraph", "Audio Graph", "Opens the sound graph window (node and link canvas, value editing, save, preview)",
                            EditorCommandInfo( "Audio", SW_EDITOR_ICON_NAME( "Settings" ) ).inMenu( EditorMenuType::Window, 2232 ) ) );
} // namespace sw::editor
