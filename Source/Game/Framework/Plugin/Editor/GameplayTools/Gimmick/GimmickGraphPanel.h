/**
 * @file GimmickGraphPanel.h
 * @brief 기믹 그래프 편집 창입니다. 선택한 오브젝트의 `GimmickComponent` 를 노드 그래프로 보이고 고칩니다 — 노드 더하기 · 지우기, 배선 잇기, 매개변수, 대상 오브젝트 고르기, 검증 문제 표시.
 * @details 언리얼 블루프린트 그래프와 유니티 Visual Scripting 그래프의 자리이고, 소스 엔진의 엔티티 입출력 편집에 가장 가깝다. 노드 그래프 캔버스(`EditorNodeGraph`)와 판단(`EditorNodeGraphRules`)은 에디터의 것을 쓰고,
 *          문서는 연 씬이고 고치는 대상은 고른 오브젝트의 `GimmickComponent` 다(유니티 ScriptMachine 의 Embedded 그래프, 언리얼 레벨 블루프린트처럼 씬과 함께 저장된다).
 *          그래서 문서 패널 기반(파일 · 상태 문서 모두 제 되돌리기 스택을 든다)을 쓰지 않고, 편집은 모델(`GimmickGraphEditModel`)이 씬의 되돌리기에 올린다. 캔버스는 그래프 문서 기반과 같은
 *          `EditorNodeGraph` 를 멤버로 들고, 고름 · 놓기 · 지우기 · 복사는 다른 그래프 창과 같은 차례로 모델과 맞춘다.
 *          노드 자리와 주석 상자도 컴포넌트에 실린다(언리얼 블루프린트가 노드 좌표 · Comment 를 애셋에 두는 것과 같다). 끌기 · 늘이기는 마우스를 놓을 때 한 편집으로 남는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/Widget/EditorNodeGraph.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"

namespace sw::editor
{
    /**
     * @class GimmickGraphPanel
     * @brief 선택한 오브젝트의 기믹을 그래프로 편집하는 창입니다.
     */
    class GimmickGraphPanel final : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 열기(`EditorPanelCollectionSubsystem::setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "gimmick_graph";
        /** @brief 창 제목입니다(ImGui 창 이름 — 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
        static constexpr const utf8* kPanelTitle = "Gimmick Graph";

        GimmickGraphPanel();

        const utf8* getPanelTitle() const override { return kPanelTitle; }
        void        shutdown() override;

    protected:
        void drawContent() override;

    private:
        /** @brief 폼에서 고른 포트 한쪽입니다. */
        struct PortChoice
        {
            string _label{};
            string _port{};
            uint32 _nodeID{ 0 };
        };
        /** @brief 이번 프레임에 캔버스에 잇는 배선 하나입니다(양 끝 핀이 모두 풀린 것만). */
        struct DrawnWire
        {
            uint32 _linkID{ 0 };
            uint32 _fromPin{ 0 };
            uint32 _toPin{ 0 };
            uint8  _bInvert{ SW_FALSE };
        };

        void refreshIssues();

        // 그리기
        void drawToolbar();
        void drawCanvasArea();
        void drawNode( const GimmickGraph::Node& node );
        void drawSidePanel();
        void drawNodeInspector();
        void drawWireSection();
        /** @brief 배선 폼의 포트 콤보입니다. @p bOutput 이면 출력 포트(From), 아니면 입력 포트(To) 목록이고 고르면 @p inoutChoice 를 바꾼다. */
        void drawPortCombo( bool bOutput, PortChoice& inoutChoice );
        void drawIssueSection();
        void handleCanvasInteractions();
        /** @brief 노드 추가 팝업이 열릴 때 묻는 노드 종류 목록입니다. 번호는 등록부 종류 목록의 자리다. */
        static void        collectAddTypes( vector<EditorGraphNodeType>& outListType );
        [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        /** @brief 배선마다 양 끝 핀을 한 번 풀어 `_listDrawnWire` 와 `_uniqueLinkedPin` 을 다시 채웁니다(노드를 그리기 전). */
        void resolveWires();

    private:
        GimmickGraphEditModel        _model;
        EditorNodeGraph              _nodeGraph;
        vector<EditorGraphNodeIssue> _listIssue;
        vector<DrawnWire>            _listDrawnWire;   ///< 프레임마다 `resolveWires` 가 채운다 — 저장 공간을 프레임 사이에 쓴다
        unordered_set<uint32>        _uniqueLinkedPin; ///< `_listDrawnWire` 의 양 끝 핀 번호. 핀마다 배선 전체를 훑지 않고 닿았는지 본다
        PortChoice                   _formFrom;
        PortChoice                   _formTo;
        EditorTextFieldDraft         _textDraft; ///< 노드 이름 · 매개변수 칸의 초안(`EditorWidgets::drawCommittedText`)
    };
} // namespace sw::editor
