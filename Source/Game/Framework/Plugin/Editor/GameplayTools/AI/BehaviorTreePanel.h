/**
 * @file BehaviorTreePanel.h
 * @brief 행동 트리 편집 창입니다. 데이터 파일(`*.bt.xml`)을 노드 그래프로 열어 노드 더하기 · 지우기 · 순서 · 부모 바꾸기 · 속성 고치기를 하고 저장합니다.
 * @details 언리얼 Behavior Tree 에디터의 자리입니다. 노드 그래프 캔버스(`EditorNodeGraph`)와 판단(`EditorNodeGraphRules`)은 에디터의 것을 쓰고, 트리의 편집 상태는 화면 없는 모델
 *          (`BehaviorTreeEditModel`)이 가진다. 문서는 `EditorDocumentPanel` 의 Data 종류 가운데 접미 `.bt.xml` 만 받는다(같은 Data 종류의 VFX 미리보기가 `.vfx.xml` 만 받는 것과 같다).
 *          노드 위치는 파일에 없다 - 편집할 때마다 트리 모양대로 자동 배치한다(루트가 왼쪽, 자식이 오른쪽, 형제 순서가 위에서 아래 = 우선순위).
 *          플레이 중에는 선택한 오브젝트의 `AIControllerComponent` 가 쥔 실행기(`BehaviorTreeRunner`)의 활성 노드를 같은 깊이 우선 번호로 맞춰 "running" 으로 표시한다(언리얼 BT 디버거에서 깜빡이는 노드).
 *          이 종류는 경로 규칙(`AssetPathRule`)을 두지 않아 카탈로그 편집기(표)의 파일 목록에 없다 - 같은 파일을 두 편집기가 쥐지 않게 한다(`BehaviorTreeAsset::kDataKind`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/PropertyGrid/EditorPropertyGrid.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeEditModel.h"

namespace sw
{
    class BehaviorTreeRunner;
} // namespace sw

namespace sw::editor
{
    /**
     * @class BehaviorTreePanel
     * @brief 행동 트리 데이터 파일 하나를 노드 그래프로 편집하는 창입니다.
     * @details 캔버스는 그래프 문서 기반(`EditorGraphDocumentPanelBase`)이 든다. 트리는 모델이 쥐어 애셋 틀(`EditorGraphDocumentPanel<T>`)은 쓰지 않는다.
     */
    class BehaviorTreePanel final : public EditorGraphDocumentPanelBase
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 열기(`EditorPanelRegistrySubsystem::setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "behavior_tree";
        /** @brief 창 제목입니다(ImGui 창 이름 - 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
        static constexpr const utf8* kPanelTitle = "Behavior Tree";

        BehaviorTreePanel();

        const utf8* getPanelTitle() const override { return kPanelTitle; }

    private:
        /** @brief 자동 배치 결과 노드 하나의 캔버스 좌표입니다. */
        struct Placement
        {
            uint32 _id{ 0 };
            float2 _position{};
        };

    protected:
        bool               canAcceptDocumentPath( string_view assetPath ) const override;
        string             captureDocumentText() const override;
        [[nodiscard]] bool applyDocumentText( string_view text ) override;
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

    private:
        // 그리기
        void drawToolbar();
        void drawCanvasArea();
        void drawNode( const BehaviorTreeEditNode& node, bool bActive );
        void drawSidePanel();
        void drawInspector( BehaviorTreeEditNode& node );
        /** @brief 노드 매개변수 구조체 하나를 칸 그리드로 그립니다. 편집은 `onGridEdited` 로 모인다. */
        void drawParamsGrid( InstancedStruct& params );
        void drawIssueList();
        /** @brief 칸 그리드가 값을 고쳤습니다. 인스펙터가 한 번의 편집으로 알립니다. */
        void onGridEdited( const PropertyInfo& prop );
        void handleCanvasInteractions();
        /** @brief 노드 추가 팝업이 열릴 때 묻는 노드 종류 목록입니다. */
        static void collectAddKinds( vector<EditorGraphNodeKind>& outListKind );
        /**
         * @brief 캔버스 단축키 Ctrl+C · X · V · D 와 노드 오른쪽 클릭 메뉴(복제 · 지우기)를 받습니다. 단위는 하위 트리다(언리얼 BT 와 같다).
         * @details 복사 버퍼는 고른 첫 노드를 루트로 한 트리 글이고(`BehaviorTreeEditModel::writeSubtree`), 붙여 넣기는 고른 노드의 맨 뒤 자식(빈 트리면 루트)이다.
         */
        void handleEditCommands();
        /** @brief 붙이거나 복제한 하위 트리 @p newID 를 고르고 구조 편집으로 남깁니다. 실패면 이유를 상태 줄에 둡니다. */
        void               attachPastedSubtree( const expected<uint32>& newID );
        [[nodiscard]] bool findGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;

        // 편집
        void    addNodeFromSelection( BehaviorNodeKind type );
        void    markStructureChanged();
        void    layoutTree();
        float32 layoutNode( uint32 id, uint32 depth, float32& inoutNextRow );

    private:
        ToolAssetLoadResult loadDocument( string_view path ) override;

    private:
        BehaviorTreeEditModel        _model;
        vector<EditorGraphNodeIssue> _listIssue;
        vector<Placement>            _listPlacement;
        vector<uint32>               _listPreorder;
        vector<string>               _listTaskName;
        EditorPropertyGrid           _grid;
        string                       _statusText;
        uint64                       _viewGeneration; ///< `_listIssue` · `_listPreorder` 를 모은 모델 세대(`BehaviorTreeEditModel::getGeneration`). 같으면 다시 모으지 않는다
        uint32                       _selectedID;
        uint8                        _bLayoutPending : 1;
        uint8                        _bSelectPending : 1;
        uint8                        _bGridEdited    : 1;
    };
} // namespace sw::editor
