#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Panels/Animation/AnimationGraphLayerEditor.h"
#include "Editor/Panels/Animation/AnimationGraphParameterEditor.h"
#include "Editor/Panels/Animation/Model/AnimationGraphPreviewViewModel.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

namespace sw::editor
{
    /**
     * @brief imgui-node-editor 로 만든 애니메이션 그래프 편집 패널입니다.
     * @details 미리보기(그래프 사본 · 플레이어 · 저절로 넘기기 · 전이 흐름)는 `AnimationGraphPreviewViewModel`(Model/, ImGui 없음)이 든다.
     */
    class AnimationGraphPanel : public EditorGraphDocumentPanel<AnimationGraphAsset>
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "animation_graph";

        /** @brief 애니메이션 그래프 도구를 생성합니다. */
        AnimationGraphPanel();
        /** @brief 노드 에디터 범위를 해제합니다. */
        ~AnimationGraphPanel() override = default;

        // ------------------------------------------------------------------------------
        // 1) EditorPanel: 제목과 그리기
        // ------------------------------------------------------------------------------
        /** @brief 애니메이션 그래프 UI 를 그립니다. */
        void drawDocumentContent() override;
        /** @brief 노드 추가, 저장, 줌 툴바를 그립니다. */
        void drawAnimationToolbar();
        /** @brief 노드 그래프 캔버스를 그립니다. */
        void               drawAnimationCanvas();
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 조건이 있는 전이 수를 반환합니다. 감시 값 `Editor.AnimationGraphConditionCount` 가 읽습니다. */
        uint32 countConditionLinks() const;
        /** @brief 전이 수를 반환합니다. 감시 값 `Editor.AnimationGraphLinkCount` 가 읽습니다. */
        uint32 getLinkCount() const { return static_cast<uint32>( _graph._listLink.size() ); }
        /** @brief 레이어 수를 반환합니다. 감시 값 `Editor.AnimationGraphLayerCount` 가 읽습니다. */
        uint32 getLayerCount() const { return static_cast<uint32>( _graph._listLayer.size() ); }
        /** @brief 본 마스크 수를 반환합니다. 감시 값 `Editor.AnimationGraphBoneMaskCount` 가 읽습니다. */
        uint32 getBoneMaskCount() const { return static_cast<uint32>( _graph._listBoneMask.size() ); }
        /** @brief 모든 본 마스크의 항목 수입니다. 감시 값 `Editor.AnimationGraphMaskEntryCount` 가 읽습니다(칠하기 · 초기화가 바꾼다). */
        uint32 countBoneMaskEntries() const;
        /** @brief 분기가 있는 몽타주 섹션 수입니다. 감시 값 `Editor.AnimationGraphBranchSectionCount` 가 읽습니다. */
        uint32 countBranchSections() const;
        /** @brief 가장 늦은 몽타주 섹션의 시작(밀리초)입니다. 감시 값 `Editor.AnimationGraphSectionStartMs` 가 읽습니다(시작 칸을 끌면 는다). */
        uint32 computeLastSectionStartMs() const;
        /** @brief 레이어 탭 계층 보기의 본 줄 수입니다. 감시 값 `Editor.AnimationGraphMaskBoneRowCount` 가 읽습니다. */
        uint32 getMaskBoneRowCount() const { return _layerEditor.getBoneRowCount(); }
        /** @brief 파라미터 선언 수입니다. 감시 값 `Editor.AnimationGraphParameterCount` 가 읽습니다. */
        uint32 getParameterCount() const { return static_cast<uint32>( _graph._listParameter.size() ); }
        /** @brief 선언에 없거나 종류가 맞지 않는 이름을 쓰는 칸 수입니다(0 이 아니면 저장한 글이 로드 오류). 감시 값 `Editor.AnimationGraphUndeclaredParameterUses` 가 읽습니다. */
        uint32 countUndeclaredParameterUses() const;

    private:
        using GraphNode = NodeType;
        using GraphLink = LinkType;

        // ------------------------------------------------------------------------------
        // 2) 그래프 조작과 JSON 로드, 저장. 공통 뼈대는 EditorGraphDocumentPanel 에 있다
        // ------------------------------------------------------------------------------
        /** @brief 기본 노드가 없으면 넣습니다. */
        void ensureDefaults() override;
        /** @brief 노드를 더하거나 뺀 그래프의 진입 노드를 맞춥니다(`AnimationGraphEditModel::fitEntryNode`). */
        void fitNodeRules( AnimationGraphAsset& inoutGraph ) const override;
        /** @brief 그래프 문서를 새 값에 읽습니다(`EditorGraphDocumentPanel::readGraph`). */
        ToolAssetLoadResult readGraph( string_view path, AnimationGraphAsset& outStaged ) const override;
        /** @brief 새 문서의 미리보기 · 레이어 고름 · 포즈 초안을 비웁니다. */
        void onGraphApplied( string_view path ) noexcept override;
        /** @brief 되돌리기 글은 펼친 그래프라 부모를 적지 않는다. 문서의 부모(`_baseID`)를 지켜 저장이 계속 차이만 쓰게 합니다. */
        [[nodiscard]] bool applyDocumentText( string_view text ) override;
        /** @brief 그래프 데이터를 저장합니다. */
        /** @brief 주어진 이름의 노드를 추가하고 그 id 를 반환합니다. */
        uint32 addNamedNode( const utf8* pName );
        /**
         * @brief 포즈 노드 종류 @p typeName 의 상태를 더하고 그 id 를 반환합니다. 정의는 종류의 첫 값(`AnimationPoseNodeRegistrySubsystem::makeDefaultDef`)이라 저장 · 되돌리기 글이 계약을 지킨다.
         * @return 모르는 종류면 더하지 않고 0 입니다.
         */
        uint32 addPoseNode( const hashed_string& typeName );
        /** @brief 노드 더하기 메뉴(도구줄 · 캔버스)의 항목입니다 — 클립 상태와 등록된 포즈 노드 종류(`AnimationPoseNodeRegistrySubsystem::getTypeNames`). */
        void collectAddKinds( vector<EditorGraphNodeKind>& outListKind );
        /** @brief 메뉴 항목 @p kindID 의 노드를 더하고 그 id 를 반환합니다(`collectAddKinds` 의 번호). */
        uint32 addNodeOfKind( uint32 kindID );
        /** @brief 핀 번호의 연결 정보를 구합니다. 포즈 타입 하나입니다. 이 그래프의 핀이 아니면 false 입니다. */
        [[nodiscard]] bool findGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        /** @brief 오른쪽 편집 영역을 그립니다. 그래프 탭(상태와 전이)과 레이어 탭(레이어와 본 마스크, `AnimationGraphLayerEditor`)입니다. */
        void drawInspector();
        /** @brief 상태와 전이 편집입니다. 이름이 곧 클립이며, 반복, 전이 조건, 블렌드를 편집합니다. */
        void drawGraphInspector();
        /** @brief 고른 상태(노드)의 클립 이름과 반복 설정입니다. 포즈 노드 상태면 그 정의(`drawPoseNodeInspector`)도 그립니다. */
        void drawStateInspector();
        /**
         * @brief 포즈 노드 상태의 정의 편집입니다 — 입력, 그리고 종류의 첫 값이 쓴 칸(가중치 파라미터 · 미러 축 · 몽타주 섹션)만 그린다(종류 이름으로 가르지 않는다).
         * @details 편집은 사본에 하고 종류의 계약(`AnimationPoseNodeRegistrySubsystem::isSatisfiedBy`)을 지킬 때만 들인다 — 저장 · 되돌리기 글이 읽히지 않는 상태를 만들지 않는다.
         *          끄는 중인 시작 칸과 아직 짝이 안 찬 분기(파라미터 · 분기는 둘 다 있거나 둘 다 없다)는 초안(`_poseDraft`)에 쌓는다 — 프레임마다 새 사본에서 시작하면
         *          끌기가 쌓이지 않고, 한 칸씩 적는 분기는 늘 계약에 걸려 적을 수 없었다.
         */
        void drawPoseNodeInspector( GraphNode& node );
        /** @brief 이름 칸 하나입니다. 치는 동안은 패널 버퍼에 두고 칸을 떠날 때 @p inoutName 에 씁니다. 바뀌었으면 true 입니다. */
        [[nodiscard]] bool drawNameField( const utf8* pID, hashed_string& inoutName );
        /** @brief 전이 목록입니다. 누르면 그 전이를 고릅니다. */
        void drawTransitionList();
        /** @brief 고른 전이의 조건(파라미터 · 비교 · 값)과 블렌드 시간입니다. */
        void drawTransitionCondition();
        /** @brief 캔버스에 상태 노드와 입출력 핀을 그립니다. */
        void drawStateNodes();
        /** @brief 캔버스에 전이 링크를 그리고, 미리보기가 탄 전이에 흐름을 보입니다. */
        void drawTransitionLinks();
        /** @brief 노드 오른쪽 클릭 메뉴(복제 · 지우기)입니다. */
        void drawNodeContextMenu();
        /** @brief 진입 노드에서 닿지 않는 노드를 찾아 캔버스에 표시합니다. */
        void updateUnreachableIssues();
        /** @brief 캔버스 편집(새 링크 잇기, 노드 추가, 지우기)을 처리합니다. */
        void handleCanvasEdits();
        /** @brief 캔버스의 노드와 링크 선택을 선택한 순서대로 따라갑니다. */
        void trackCanvasSelection();
        /** @brief 선택한 노드 둘을 먼저 선택한 것에서 나중에 선택한 것으로 연결합니다. */
        void linkSelectedNodes();

    private:
        AnimationGraphPreviewViewModel _preview;              ///< 미리보기 그래프 사본 · 플레이어 · 재생 상태
        AnimationGraphLayerEditor      _layerEditor;          ///< 레이어 탭의 레이어 · 본 마스크 편집
        AnimationGraphParameterEditor  _parameterEditor;      ///< 파라미터 탭의 선언 목록 편집
        string                         _nameEditBuffer;       ///< 상태 이름 입력란의 텍스트
        string                         _nameFieldBuffer;      ///< 치는 중인 이름 칸의 텍스트(`drawNameField`)
        string                         _nameFieldShown;       ///< 치지 않는 이름 칸이 보이는 텍스트(프레임마다 값에서 다시 쓴다)
        vector<hashed_string>          _listPoseTypeName;     ///< 노드 더하기 메뉴의 포즈 노드 종류(`collectAddKinds` 가 채운다)
        uint32                         _nameFieldID;          ///< 치는 중인 이름 칸의 ImGui id(0 = 없음)
        AnimationGraphPoseNodeDef      _poseDraft;            ///< 아직 들이지 않은 포즈 노드 정의(`_poseDraftNodeID` 가 0 이면 없다)
        uint32                         _poseDraftNodeID;      ///< 초안의 노드 id(0 = 초안 없음)
        vector<uint32>                 _listSelectionOrder;   ///< 캔버스에서 선택한 노드를 선택한 순서대로 담는다
        vector<EditorGraphNodeIssue>   _listUnreachableIssue; ///< 진입에서 닿지 못하는 상태(`_unreachableGraphKey` 의 그래프로 셈했다)
        uint64                         _unreachableGraphKey;  ///< 위 판정을 셈한 노드 · 전환 · 진입의 해시
        uint32                         _selectedNodeID;
        uint32                         _selectedLinkID;
        uint32                         _canvasLinkID; ///< 지난 프레임에 캔버스에서 선택한 링크다. 바뀐 때만 따라간다
    };
} // namespace sw::editor
