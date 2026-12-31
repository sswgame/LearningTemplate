/**
 * @file MaterialGraphViewModel.h
 * @brief 머티리얼 그래프 창의 모델 — 고치는 그래프 사본, 고른 노드, 핀 표, 잇기 · 넣기 · 지우기 · 값 고치기, 컴파일 문제, 미리보기 생성물, 저장. ImGui 를 모릅니다.
 * @details 패널(`MaterialGraphPanel`)은 캔버스와 인스펙터를 그리고 캔버스가 낸 id 를 넘기기만 한다 — 소리 그래프 창(`AudioGraphViewModel`)과 같은 선이다. 연결의 기준은 받는 노드의 `_listLink` 이고 캔버스 링크는 그것을 그린 것이다.
 *          미리보기는 머티리얼 창의 미리보기 구(`MaterialViewModel`)를 그대로 쓴다. 저장 전 편집은 작업 도메인(`scratch`)에 생성해 콘텐츠를 건드리지 않는다(`MaterialGraphCooker::makePreviewPaths`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Material/MaterialGraphCompileResult.h"
#include "Dev/Tools/Material/MaterialGraphDef.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Panels/Asset/Material/Model/MaterialViewModel.h"
#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

namespace sw
{
    class AssetPaths;
    class DiskPath;
    class MaterialGraphNodeLibrary;
    class Scene;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /** @brief 파일에서 읽은 그래프 하나입니다(`MaterialGraphViewModel::readDocument` 가 채우고 넘겨받기가 사본으로 옮긴다). */
    struct MaterialGraphDocument
    {
        MaterialGraphDef _graph{};
        string           _basePath{}; ///< 파일의 `_base`
    };

    /** @brief 컴파일하는 워커에 넘기는 값입니다(고치는 그래프의 사본과 그때의 노드 종류 표). */
    struct MaterialGraphCompileInput
    {
        shared_ptr<const MaterialGraphNodeLibrary> _pTypes{};
        MaterialGraphDef                           _graph{};
        string                                     _graphID{};
    };

    /** @brief 미리보기 파일을 쓰는 워커에 넘기는 값입니다(컴파일 결과의 사본). */
    struct MaterialGraphPreviewInput
    {
        const AssetPaths*          _pAssetPaths{ nullptr }; ///< 게임 스레드가 찾아 싣는다(워커는 에디터 범위를 찾지 않는다)
        string                     _graphID{};
        MaterialGraphCompileResult _result{};
    };

    /** @brief 워커가 쓴 미리보기 파일입니다. 쓰지 못했으면 경로가 비어 있습니다. */
    struct MaterialGraphPreviewFiles
    {
        string _graphID{};      ///< 어느 그래프의 것인지 — 쓰는 사이 창이 다른 문서를 열 수 있다
        string _materialPath{}; ///< 구에 걸 머티리얼
        string _shaderPath{};   ///< 그 머티리얼이 가리키는 생성 셰이더
        uint32 _writtenCount{ 0 };
    };

    /**
     * @class MaterialGraphViewModel
     * @brief 머티리얼 그래프 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class MaterialGraphViewModel final : public EditorNamedGraphEditModel<MaterialGraphDef, MaterialGraphDocument>
    {
    public:
        /** @brief 캔버스에 그릴 링크 하나입니다. 링크 id 는 입력 핀 id 다. */
        struct CanvasLink
        {
            uint32 _inputPin{ 0 };
            uint32 _outputPin{ 0 };
        };

        /** @brief 핀 id 산식입니다. 핀 번호의 위쪽 절반이 출력 핀이다. */
        static constexpr EditorGraphPinCode kPinCode{ 256 };
        /** @brief 핀 번호에서 출력 핀을 가르는 값입니다. 쪽마다 핀이 이보다 많으면 id 가 겹치므로 `rebuildPins` 가 넘는 핀을 오류로 알리고 뗀다. */
        static constexpr uint32 kOutputPinBase = 128;
        /** @brief 미리보기를 다시 만드는 간격(프레임)입니다. 끄는 동안 프레임마다 파일을 쓰지 않는다. */
        static constexpr uint32 kPreviewIntervalFrames = 10;

        MaterialGraphViewModel();

        // ------------------------------------------------------------------------------
        // 1) 읽기 · 쓰기 · 되돌리기
        // ------------------------------------------------------------------------------
        // 문서 읽기는 기반의 `loadDocument` 다(`_base` 를 펼쳐 사본으로 읽는다. 없는 파일도 `Invalid` 다).
        /** @brief 팩의 노드 종류(`*.matnodes.xml`)를 다시 읽기 시작합니다. 콘텐츠 트리 훑기와 선언 읽기는 워커가 하고 갈아 끼우기는 `updatePackTypes` 가 합니다. */
        void reloadPackTypes();
        /** @brief `reloadPackTypes` 와 같고 훑을 콘텐츠 뿌리를 받습니다(에디터 서비스 없이 도는 테스트). */
        void reloadPackTypes( const AbsolutePath& contentRoot );
        /** @brief 워커가 읽은 노드 종류 표가 왔으면 갈아 끼우고 핀 표를 다시 맞춥니다(틀린 선언은 오류로 남고 그 종류는 빠진다). 그리기마다 부릅니다. */
        void updatePackTypes();
        /** @brief 팩 노드 종류를 읽은 적이 있으면 true 입니다. 전에는 팩 노드의 핀이 없으므로 창은 "불러오는 중" 을 그립니다. */
        [[nodiscard]] bool isReady() const { return _packTypeGeneration > 0; }
        /** @brief 노드 종류 표를 갈아 끼울 때마다 오르는 번호입니다. 패널은 달라지면 노드 메뉴를 다시 짓습니다. */
        [[nodiscard]] uint32 getPackTypeGeneration() const { return _packTypeGeneration; }
        /** @brief 이 창의 노드 종류 표입니다(엔진 등록 + 팩). 종류의 포인터는 `getPackTypeGeneration` 이 오르면 무효입니다. */
        [[nodiscard]] const MaterialGraphNodeLibrary& getNodeTypes() const { return *_pTypes; }
        /** @brief 사본을 되돌리기 글로 바꿉니다. 고른 노드는 남아 있으면 이어 고릅니다. 읽지 못하면 오류를 남기고 사본 · 고름을 그대로 두며 false 입니다. */
        [[nodiscard]] bool   applyText( string_view text );
        [[nodiscard]] string captureText() const { return _graph.saveToString(); }
        /** @brief 컴파일을 통과하면(하위 그래프는 검사 없이) @p diskPath 에 씁니다. 통과하지 못하면 쓰지 않고 false 입니다 — 생성물을 만들 수 없는 파일을 남기지 않는다. 생성은 저장 뒤 임포터가 한다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const DiskPath& diskPath );

        // ------------------------------------------------------------------------------
        // 2) 캔버스 편집
        // ------------------------------------------------------------------------------
        [[nodiscard]] const float2&                getNodePosition( uint32 nodeIndex ) const override { return _graph._listNode[nodeIndex]._position; }
        [[nodiscard]] const EditorGraphEditLabels& getEditLabels() const override;
        [[nodiscard]] uint32                       makeInputPinID( uint32 nodeIndex, uint32 slot ) const { return kPinCode.encode( makeNodeID( nodeIndex ), slot ); }
        [[nodiscard]] uint32                       makeOutputPinID( uint32 nodeIndex, uint32 slot ) const { return kPinCode.encode( makeNodeID( nodeIndex ), kOutputPinBase + slot ); }
        /** @brief 핀 id 를 풉니다. 지금 사본에 없는 핀이면 false 입니다. */
        [[nodiscard]] bool tryDecodePin( uint32 pinID, uint32& outNodeIndex, uint32& outSlot, bool& outbInput ) const;
        /** @brief 노드의 입력 핀들입니다(종류 선언, 하위 그래프는 그 파일). 편집이 바뀔 때만 다시 만든다. */
        [[nodiscard]] const vector<MaterialGraphPinInfo>& getInputPins( uint32 nodeIndex ) const { return _listNodePin[nodeIndex]._listInput; }
        [[nodiscard]] const vector<MaterialGraphPinInfo>& getOutputPins( uint32 nodeIndex ) const { return _listNodePin[nodeIndex]._listOutput; }

        /** @brief 출력 핀에서 입력 핀으로 잇습니다. 입력 핀의 앞 링크는 바뀝니다. 고리가 생기면 false 이고 사본은 그대로입니다. */
        bool connectPins( uint32 fromPin, uint32 toPin );
        /** @brief 입력 핀의 링크를 끊습니다(캔버스의 링크 id 는 입력 핀 id 다). */
        bool disconnectInputPin( uint32 inputPin );
        /** @brief 종류 @p typeName 의 노드를 자리 @p canvasPosition 에 넣고 고릅니다. 이름은 종류 이름 + 겹치지 않는 번호입니다. */
        bool addNode( string_view typeName, const float2& canvasPosition );
        /** @brief `addNode` 와 같되 노드의 에셋(텍스처 · 하위 그래프 파일)을 @p assetPath 로 채웁니다 — 에셋을 캔버스에 놓은 것이 되돌리기 한 단계다. */
        bool addAssetNode( string_view typeName, const float2& canvasPosition, string_view assetPath );
        /** @brief 링크(id 는 입력 핀 id)를 끊고 노드를 지웁니다. 지운 노드를 읽던 링크도 지운다. */
        void applyRemovals( const vector<uint32>& listLinkID, const vector<uint32>& listNodeID ) override;
        /** @brief 캔버스를 그리기 시작합니다. 링크 표(`getCanvasLinks`)가 낡았으면 다시 만든다. */
        void beginCanvasFrame() override;
        /** @brief 그릴 링크입니다. 링크 · 노드가 바뀐 때만 다시 만든다(프레임마다 이름으로 노드를 찾지 않는다). */
        [[nodiscard]] const vector<CanvasLink>& getCanvasLinks() const { return _listCanvasLink; }

        // ------------------------------------------------------------------------------
        // 3) 인스펙터
        // ------------------------------------------------------------------------------
        /** @brief 보일 값 글입니다. 적지 않았으면 @p defaultText 입니다. 에셋 설정(`MaterialGraphValueType::Asset`)은 `guid:` 를 지금 경로로 풀어 보이고, 풀 수 없으면 적힌 글 그대로입니다(컴파일이 문제로 알린다). */
        [[nodiscard]] string readValue( uint32 nodeIndex, string_view name, string_view defaultText ) const;
        /** @brief 노드의 값을 고칩니다. 에셋 설정은 경로를 받아 정체성 참조(`guid:<32자>`)로 적습니다. */
        void setValue( uint32 nodeIndex, string_view name, string_view text );
        /** @brief 노드의 에셋을 고칩니다(텍스처 기본값 · 하위 그래프). 핀이 달라질 수 있어 핀 표를 다시 만든다. */
        void setAssetPath( uint32 nodeIndex, string_view path );

        // ------------------------------------------------------------------------------
        // 4) 컴파일 · 미리보기
        // ------------------------------------------------------------------------------
        /** @brief 마지막으로 끝난 컴파일의 문제입니다. `isCompiling` 이면 지금 사본보다 앞선 편집의 것입니다. */
        [[nodiscard]] const vector<MaterialGraphIssue>& getIssues() const { return _result._listIssue; }
        /** @brief 캔버스 노드에 붙일 문제입니다(하위 그래프 안의 문제는 바깥 노드에 붙는다). `refreshCompile` 이 다시 센 때만 다시 만든다. */
        [[nodiscard]] const vector<EditorGraphNodeIssue>& getCanvasIssues() const { return _listCanvasIssue; }
        /** @brief `getCanvasIssues` 가 바뀔 때마다 오르는 번호입니다(1 부터). 패널은 번호가 달라졌을 때만 캔버스에 목록을 넘긴다(캔버스는 받은 목록을 지우지 않고 쥔다). */
        [[nodiscard]] uint64 getCanvasIssueGeneration() const { return _canvasIssueGeneration; }
        [[nodiscard]] bool   isSubgraphDocument() const { return _bSubgraph; }
        /**
         * @brief 끝난 컴파일의 결과를 받고, 편집이 있었으면 사본을 워커에 넘겨 다시 컴파일합니다. 그리기마다 부릅니다.
         * @details 컴파일하는 동안의 편집은 도는 것을 버리지 않고 끝난 뒤에 이어 컴파일한다 — 값을 끄는 동안에도 문제 목록과 미리보기가 따라온다. 문서나 노드 종류 표가 바뀌면 버린다.
         */
        void refreshCompile( string_view documentPath );
        /** @brief 아직 결과를 받지 않은 편집이 있으면 true 입니다. */
        [[nodiscard]] bool isCompiling() const { return _bCompileDirty == SW_TRUE || _bCompileRunning == SW_TRUE; }
        /** @brief 새 미리보기 씬에 구를 놓습니다. */
        void populatePreview( Scene& scene );
        /** @brief 미리보기 도형입니다(`MaterialViewModel::getPreviewModel` · `setPreviewModel` — 머티리얼 창과 같은 일). */
        const string& getPreviewModel() const { return _preview.getPreviewModel(); }
        void          setPreviewModel( Scene* pScene, string_view meshID ) { _preview.setPreviewModel( pScene, meshID ); }
        /**
         * @brief 컴파일이 통과한 새 내용을 미리보기 자리에 쓰고 구에 겁니다. 문제가 있으면 앞 그림을 그대로 둡니다. 간격(`kPreviewIntervalFrames`)마다 한 번이고 그리기마다 부릅니다.
         * @details 파일은 워커가 쓰고(디스크가 느리면 프레임을 넘긴다), 다 쓴 프레임의 부르기가 구에 건다. 쓰는 동안의 편집은 끝난 뒤에 이어 쓴다 — 같은 파일을 두 워커가 쓰지 않는다.
         */
        void refreshPreview( Scene* pScene, string_view documentPath );
        /** @brief 구에 건 생성 셰이더가 컴파일에 졌으면 그 컴파일러 글입니다. 그래프 검사를 통과해도 HLSL 은 틀릴 수 있습니다(`Custom` 본문). */
        [[nodiscard]] optional<string> findPreviewCompileFailure() const;

    private:
        struct NodePins
        {
            vector<MaterialGraphPinInfo> _listInput;
            vector<MaterialGraphPinInfo> _listOutput;
        };

        expected<ReadResult, string> readDocument( string_view path, MaterialGraphDocument& outStaged, string& outStatus ) const override;
        /** @brief 읽은 그래프를 사본으로 받고 고름 · 쌓인 편집 · 미리보기를 새 문서에 맞춥니다. */
        void applyDocument( string_view path, MaterialGraphDocument&& staged, ReadResult result ) noexcept override;

        /** @brief 핫 리로드가 에셋을 다시 읽은 횟수입니다(`HotReloadTrackerSubsystem`, 없으면 0). */
        [[nodiscard]] static uint32 getAssetReloadCount();
        /** @brief 에셋이 다시 읽혔으면 팩 선언을 다시 읽기 시작합니다. 컴파일 · 미리보기는 `updatePackTypes` 가 다시 맞춥니다(생성물은 핫 리로드가 맞춘다). */
        void applyChangedSources();
        /** @brief 끝난 컴파일을 이 창의 결과로 삼고 캔버스 문제 목록을 다시 만듭니다. 미리보기는 새 결과로 다시 씁니다. */
        void applyCompileResult( MaterialGraphCompileResult&& result );
        /** @brief 도는 컴파일을 버리고 다시 컴파일할 것으로 표시합니다(문서 · 노드 종류 표가 바뀌었다). */
        void restartCompile();
        /** @brief 워커가 쓴 미리보기 파일을 구에 겁니다. 이미 든 머티리얼이면 다시 읽게 합니다. */
        void applyPreviewFiles( Scene& scene, string_view documentPath, const MaterialGraphPreviewFiles& files );
        /** @brief 읽은 노드 종류 표로 갈아 끼우고 핀 · 컴파일을 다시 맞춥니다. */
        void applyPackTypes( shared_ptr<const MaterialGraphNodeLibrary>&& pTypes );

        [[nodiscard]] string_view getNodeName( uint32 nodeIndex ) const override { return _graph._listNode[nodeIndex]._name; }
        void                      setNodePosition( uint32 nodeIndex, const float2& position ) override { _graph._listNode[nodeIndex]._position = position; }
        /** @brief 셰이더를 바꾸는 편집을 쌓습니다(노드 · 링크 · 값). 자리 · 주석처럼 그림만 바꾸는 편집은 `queueEdit` 이다. */
        void recordEdit( const utf8* pLabel );
        /** @brief 노드 목록이 바뀐 사본에 캔버스 id 와 핀 표를 다시 맞춥니다. */
        void rebuildPins();
        /** @brief 노드 하나의 핀 표만 다시 만듭니다. 핀은 그 노드의 정의로 정해지고 노드 id 는 이름을 따르므로 값 · 에셋 편집은 이것으로 족하다. */
        void rebuildNodePins( size_t nodeIndex );
        /** @brief 받는 노드의 `_listLink` 를 캔버스 링크 표로 옮깁니다. */
        void rebuildCanvasLinks();
        /** @brief 노드 @p fromIndex 의 입력을 거슬러 @p targetIndex 에 닿으면 true 입니다(고리 검사). */
        [[nodiscard]] bool usesNode( uint32 fromIndex, uint32 targetIndex, vector<uint8>& inoutListSeen ) const;

    private:
        shared_ptr<const MaterialGraphNodeLibrary>                                    _pTypes;                ///< 이 창의 노드 종류 표(늘 있다). 바뀌지 않는 표를 갈아 끼우므로 도는 컴파일은 옛 표를 쥔다
        EditorBackgroundJob<AbsolutePath, shared_ptr<const MaterialGraphNodeLibrary>> _packTypeJob;           ///< 선언 파일 모으기 · 읽기(콘텐츠 트리 훑기)
        EditorBackgroundJob<MaterialGraphCompileInput, MaterialGraphCompileResult>    _compileJob;            ///< 사본 컴파일
        EditorBackgroundJob<MaterialGraphPreviewInput, MaterialGraphPreviewFiles>     _previewJob;            ///< 미리보기 파일 쓰기
        MaterialGraphCompileResult                                                    _result;                ///< 마지막으로 끝난 컴파일
        vector<EditorGraphNodeIssue>                                                  _listCanvasIssue;       ///< `_result` 의 문제를 캔버스 노드 id 로 옮긴 것
        uint64                                                                        _canvasIssueGeneration; ///< `_listCanvasIssue` 를 다시 만들 때마다 오른다
        MaterialViewModel                                                             _preview;               ///< 미리보기 구(머티리얼 창과 같은 일) — 사본 칸은 쓰지 않는다
        vector<NodePins>                                                              _listNodePin;           ///< 노드 번호와 같은 순서의 핀 표
        vector<CanvasLink>                                                            _listCanvasLink;        ///< 그릴 링크(`_bLinksDirty` 가 꺼져 있으면 사본의 링크와 같다)
        string                                                                        _basePath;              ///< 파일의 `_base`(저장이 부모와 다른 칸만 적는다)
        string                                                                        _previewShaderPath;     ///< 구에 건 미리보기 머티리얼이 가리키는 생성 셰이더
        uint32                                                                        _previewFramesLeft;
        uint32                                                                        _seenAssetReloadCount; ///< 마지막으로 선언을 읽을 때의 `getAssetReloadCount`
        uint32                                                                        _packTypeGeneration;   ///< `getPackTypeGeneration`
        uint8                                                                         _bCompileDirty   : 1;  ///< 아직 컴파일에 싣지 않은 편집이 있다
        uint8                                                                         _bCompileRunning : 1;  ///< 낸 컴파일의 결과를 아직 받지 않았다
        uint8                                                                         _bPreviewDirty   : 1;  ///< `_result` 를 아직 미리보기에 쓰지 않았다
        uint8                                                                         _bSubgraph       : 1;
        uint8                                                                         _bLinksDirty     : 1;
    };
} // namespace sw::editor
