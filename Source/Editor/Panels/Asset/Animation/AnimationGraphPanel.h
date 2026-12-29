#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Panels/Asset/Animation/Model/AnimationGraphPreviewViewModel.h"
#include "Editor/Panels/Asset/Animation/Model/BoneMaskHierarchy.h"
#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

namespace sw
{
    enum class AnimationParameterType : uint8;
    class Skeleton;
    struct AnimationBoneMaskDef;
    struct AnimationGraphLayerDef;
    class AnimationGraphAsset;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;

    /**
     * @brief imgui-node-editor 로 만든 애니메이션 그래프 편집 패널입니다.
     * @details 미리보기(그래프 사본 · 플레이어 · 저절로 넘기기 · 전이 흐름)는 `AnimationGraphPreviewViewModel`(Model/, ImGui 없음)이 든다.
     */
    class AnimationGraphPanel : public EditorGraphDocumentPanel<AnimationGraphAsset>
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "animation_graph";

        /** @brief 애니메이션 그래프 도구를 생성합니다. */
        AnimationGraphPanel();
        /** @brief 노드 에디터 범위를 해제합니다. */
        ~AnimationGraphPanel() override = default;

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

    protected:
        // ------------------------------------------------------------------------------
        // 1) EditorPanel: 제목과 그리기
        // ------------------------------------------------------------------------------
        /** @brief 애니메이션 그래프 UI 를 그립니다. */
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        // ------------------------------------------------------------------------------
        // 2) 그래프 조작과 JSON 로드, 저장. 공통 뼈대는 EditorGraphDocumentPanel 에 있다
        // ------------------------------------------------------------------------------
        /** @brief 기본 노드가 없으면 넣습니다. */
        void ensureDefaults() override;

        /** @brief 노드를 더하거나 뺀 그래프의 진입 노드를 맞춥니다(`AnimationGraphEditModel::fitEntryNode`). */
        void applyNodeRules( AnimationGraphAsset& inoutGraph ) const override;

        /** @brief 되돌리기 글은 펼친 그래프라 부모를 적지 않는다. 문서의 부모(`_baseID`)를 지켜 저장이 계속 차이만 쓰게 합니다. */
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

    private:
        /**
         * @brief 파라미터 탭입니다. 패널이 하나 들고 그래프를 빌려 그립니다.
         * @details 유니티 Animator 창의 Parameters 탭 · 언리얼 AnimBP 변수 목록 자리다. 조건 · 가중치 · 분기 칸은 글을 적지 않고 이 목록에서 종류가 맞는 것만 고른다.
         *          그래서 로드의 선언 대조(`AnimationGraphAsset::validateParameterUses`)에서 오류가 날 이름을 에디터가 쓰지 않는다. 편집 명령은 `AnimationGraphEditModel` 에 있다.
         */
        class ParameterEditor
        {
        public:
            /**
             * @brief 파라미터 목록(이름 · 종류 · 기본값 · 쓰임)과 더하기 · 지우기를 그립니다. 편집은 @p recorder 로 알린다.
             * @return 이번 프레임에 고쳤으면 true 입니다(패널은 이름이 바뀌었을 수 있는 초안을 버린다).
             */
            bool draw( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder );

            /**
             * @brief 파라미터 이름 칸입니다. 선언 가운데 종류가 @p type 나 @p otherType 인 것만 보이고, @p bAllowNone 이면 맨 앞에 "(none)" 이 있습니다.
             * @details 상자는 @p pMark, 항목은 `<pMark>.<이름>` · `<pMark>.none` 으로 시나리오 표지를 남긴다. 선언에 없는 이름이 들어 있으면(손으로 고친 파일) 미리보기에 그렇게 보인다.
             * @return 고른 이름이 바뀌었으면 true 입니다.
             */
            static bool drawPicker( const utf8* pID, const utf8* pMark, const AnimationGraphAsset& graph, hashed_string& inoutName, AnimationParameterType type, AnimationParameterType otherType,
                                    bool bAllowNone );

        private:
            EditorTextFieldDraft                 _nameDraft; ///< 파라미터 이름 칸의 초안
            unordered_map<hashed_string, uint32> _useCount;  ///< 이름마다 쓰는 칸 수(프레임마다 한 번 훑어 채운다 — 줄마다 그래프를 다시 훑지 않는다)
        };

        /**
         * @brief 레이어 · 본 마스크 편집 영역입니다. 패널이 하나 들고 그래프를 빌려 그립니다.
         * @details 유니티 Animator 의 Layers 탭(레이어마다 가중치 · 마스크 · 합치기)과 Avatar Mask, 언리얼 Layered Blend Per Bone 의 Branch Filter 에 해당한다.
         *          편집은 저장했을 때 다시 읽히는 값만 만든다 — 이름은 비지 않고 겹치지 않으며, 레이어가 쓰는 마스크는 지울 수 없고, 마스크는 항목이 하나 이상이다.
         *          그래서 로드 오류(`AnimationGraphAsset::addLayers`)가 될 파일을 에디터가 쓰지 않는다. 그래프는 스켈레톤을 모르므로 본 이름은 고른 검증 스켈레톤
         *          (`_skeletonPath`, 그래프에 저장하지 않는다)이 있을 때 계층 보기(`BoneMaskHierarchy`)가 맞춰 보고, 없는 본은 이름으로 알린다(애니메이터도 스켈레톤에 맞출 때 오류로 알린다).
         */
        class LayerEditor
        {
        public:
            LayerEditor();

            /**
             * @brief 레이어와 본 마스크 목록, 고른 항목의 값을 그립니다.
             * @return 고쳤으면 Undo 에 남길 이름이고, 고치지 않았으면 nullptr 입니다.
             */
            const utf8* draw( AnimationGraphAsset& inoutGraph );
            /** @brief 고른 항목을 풉니다. 문서를 다시 읽거나 바꿀 때 부릅니다. */
            void clearSelection();
            /** @brief 계층 보기가 지난 그리기에 펼친 본 줄 수입니다(감시 값 `Editor.AnimationGraphMaskBoneRowCount`). 검증 스켈레톤이 없으면 0 입니다. */
            uint32 getBoneRowCount() const { return static_cast<uint32>( _listBoneRow.size() ); }

        private:
            const utf8* drawLayers( AnimationGraphAsset& inoutGraph );
            const utf8* drawBoneMasks( AnimationGraphAsset& inoutGraph );
            /** @brief 레이어 목록과 추가 · 삭제 · 순서 버튼입니다. 편집했으면 되돌리기 이름을 돌려줍니다. */
            const utf8* drawLayerList( AnimationGraphAsset& inoutGraph );
            /** @brief 고른 레이어의 이름 · 클립 · 마스크 행입니다. 편집했으면 @p pInoutEdit 에 되돌리기 이름을 둡니다. */
            void drawLayerIdentityRows( AnimationGraphAsset& inoutGraph, AnimationGraphLayerDef& inoutLayer, const utf8*& pInoutEdit );
            /** @brief 고른 레이어의 가중치 · 가중치 파라미터(@p graph 의 선언에서 고른다) · 블렌드 · 반복 · 반감기 행입니다. */
            void drawLayerBlendRows( const AnimationGraphAsset& graph, AnimationGraphLayerDef& inoutLayer, const utf8*& pInoutEdit );
            /** @brief 본 마스크 목록과 추가 · 삭제 버튼입니다. */
            const utf8* drawMaskList( AnimationGraphAsset& inoutGraph );
            /** @brief 고른 마스크의 이름과 프리셋 파일 행입니다. 이름을 바꾸면 그 마스크를 쓰는 레이어도 따라 옮깁니다. */
            void drawMaskSourceRows( AnimationGraphAsset& inoutGraph, AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit );
            /** @brief 고른 마스크의 본 항목 표와 항목 추가 · 삭제입니다. 프리셋 마스크는 보이기만 합니다. */
            void drawMaskEntries( AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit );
            /**
             * @brief 검증 스켈레톤 칸과, 그 스켈레톤 계층 위의 본마다 최종 가중치(막대) · 출처, 고른 본의 칠하기 · 초기화입니다(언리얼 Blend Profile · 유니티 Avatar Mask 의 트리).
             * @details 가중치 막대는 데이터라 강조색이고, 이 본의 항목은 본문 색 · 물려받은 값은 흐린 색이다. 프리셋 마스크는 보이기만 한다(그 파일이 원본이다).
             */
            void drawMaskHierarchy( AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit );
            /** @brief 칸의 검증 스켈레톤 경로를 읽습니다(칸을 떠날 때 한 번 — 치는 글자마다 읽으면 반쪽 경로마다 읽기 오류가 남는다). 읽지 못하면 스켈레톤을 비웁니다. */
            void applySkeletonPath();
            /** @brief 고른 검증 스켈레톤의 루트 본 이름입니다(새 마스크의 첫 항목). 스켈레톤이 없으면 빈 이름입니다. */
            hashed_string getRootBoneName() const;
            /** @brief 본 줄 하나(들여쓰기 · 가중치 막대 · 이름)를 그립니다. 누르면 그 본을 고릅니다. */
            void drawBoneRow( const BoneMaskBoneRow& row, uint32 rowIndex );

        private:
            EditorTextFieldDraft     _textDraft;       ///< 이름 · 클립 · 슬롯 · 본 칸의 초안(`EditorWidgets::drawCommittedText`)
            ListSelection            _selectedLayer;   ///< 고른 레이어 순번이다
            ListSelection            _selectedMask;    ///< 고른 본 마스크 순번이다
            string                   _skeletonPath;    ///< 마스크를 맞춰 볼 검증 스켈레톤(`*.skeleton.xml`)이다. 그래프에 저장하지 않는다
            SharedAssetRef<Skeleton> _pSkeleton;       ///< 검증 스켈레톤(공유 캐시의 한 벌)이다. 읽지 못했으면 nullptr 이다
            vector<BoneMaskBoneRow>  _listBoneRow;     ///< 고른 마스크를 스켈레톤에 펼친 줄(스켈레톤 · 마스크 항목이 바뀔 때만 다시 만든다)
            uint64                   _builtMaskKey;    ///< `_listBoneRow` 를 만든 스켈레톤 · 마스크 항목의 해시
            vector<hashed_string>    _listMissingBone; ///< 마스크가 가리키지만 스켈레톤에 없는 본
            hashed_string            _selectedBone;    ///< 계층 보기에서 고른 본이다. 비면 없다
            float32                  _paintWeight;     ///< 칠할 가중치(0 ~ 1)
        };

        using GraphNode = NodeType;
        using GraphLink = LinkType;

        /** @brief 그래프 문서를 새 값에 읽습니다(`EditorGraphDocumentPanel::readGraph`). */
        ReadResult readGraph( string_view path, AnimationGraphAsset& outStaged ) const override;
        /** @brief 새 문서의 미리보기 · 레이어 고름 · 포즈 초안을 비웁니다. */
        void onGraphApplied( string_view path ) noexcept override;
        /** @brief 주어진 이름의 노드를 추가하고 그 id 를 반환합니다. */
        uint32 addNamedNode( const utf8* pName );
        /**
         * @brief 포즈 노드 종류 @p typeName 의 상태를 더하고 그 id 를 반환합니다. 정의는 종류의 첫 값(`AnimationPoseNodeRegistrySubsystem::tryMakeDefaultDef`)이라 저장 · 되돌리기 글이 계약을 지킨다.
         * @return 모르는 종류면 더하지 않고 0 입니다.
         */
        uint32 addPoseNode( const hashed_string& typeName );
        /** @brief 노드 더하기 메뉴(도구줄 · 캔버스)의 항목입니다 — 클립 상태와 등록된 포즈 노드 종류(`AnimationPoseNodeRegistrySubsystem::getTypeNames`). */
        void collectAddTypes( vector<EditorGraphNodeType>& outListType );
        /** @brief 메뉴 항목 @p typeID 의 노드를 더하고 그 id 를 반환합니다(`collectAddTypes` 의 번호). */
        uint32 addNodeOfType( uint32 typeID );
        /** @brief 핀 번호의 연결 정보를 구합니다. 포즈 타입 하나입니다. 이 그래프의 핀이 아니면 false 입니다. */
        [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        /** @brief 오른쪽 편집 영역을 그립니다. 그래프 탭(상태와 전이)과 레이어 탭(레이어와 본 마스크, `LayerEditor`)입니다. */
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
        /** @brief 이름 칸 하나입니다(`EditorWidgets::drawCommittedText`). 칸을 떠날 때 @p inoutName 에 씁니다. 바뀌었으면 true 입니다. */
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
        /** @brief 노드 추가, 저장, 줌 툴바를 그립니다. */
        void drawAnimationToolbar();
        /** @brief 노드 그래프 캔버스를 그립니다. */
        void drawAnimationCanvas();

    private:
        AnimationGraphPreviewViewModel _preview;             ///< 미리보기 그래프 사본 · 플레이어 · 재생 상태
        LayerEditor                    _layerEditor;         ///< 레이어 탭의 레이어 · 본 마스크 편집
        ParameterEditor                _parameterEditor;     ///< 파라미터 탭의 선언 목록 편집
        EditorTextFieldDraft           _nameDraft;           ///< 상태 이름 · 포즈 노드 이름 칸의 초안(`EditorWidgets::drawCommittedText`)
        vector<hashed_string>          _listPoseTypeName;    ///< 노드 더하기 메뉴의 포즈 노드 종류(`collectAddTypes` 가 채운다)
        AnimationGraphPoseNodeDef      _poseDraft;           ///< 아직 들이지 않은 포즈 노드 정의(`_poseDraftNodeID` 가 0 이면 없다)
        uint32                         _poseDraftNodeID;     ///< 초안의 노드 id(0 = 초안 없음)
        vector<uint32>                 _listSelectionOrder;  ///< 캔버스에서 선택한 노드를 선택한 순서대로 담는다
        unordered_set<uint32>          _uniqueLinkedIn;      ///< 그린 프레임의 전이가 들어오는 노드(`drawStateNodes` 가 다시 채운다 — 저장 공간을 프레임 사이에 쓴다)
        unordered_set<uint32>          _uniqueLinkedOut;     ///< 그린 프레임의 전이가 나가는 노드
        uint64                         _unreachableGraphKey; ///< 캔버스에 넘긴 도달 판정을 셈한 노드 · 전환 · 진입의 해시
        uint32                         _selectedNodeID;
        uint32                         _selectedLinkID;
        uint32                         _canvasLinkID; ///< 지난 프레임에 캔버스에서 선택한 링크다. 바뀐 때만 따라간다
    };
} // namespace sw::editor
