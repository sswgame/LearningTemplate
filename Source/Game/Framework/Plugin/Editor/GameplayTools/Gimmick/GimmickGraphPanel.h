/**
 * @file GimmickGraphPanel.h
 * @brief 기믹 그래프 편집 창입니다. 선택한 오브젝트의 `GimmickComponent` 를 노드 그래프로 보이고 고칩니다 — 노드 더하기 · 지우기, 배선 잇기, 매개변수, 대상 오브젝트 고르기, 검증 문제 표시.
 * @details 언리얼 블루프린트 그래프와 유니티 Visual Scripting 그래프의 자리이고, 소스 엔진의 엔티티 입출력 편집에 가장 가깝다. 노드 그래프 캔버스(`EditorNodeGraph`)와 판단(`EditorNodeGraphRules`)은 에디터의 것을 쓰고,
 *          문서는 연 씬이고 고치는 대상은 고른 오브젝트의 `GimmickComponent` 다(유니티 ScriptMachine 의 Embedded 그래프, 언리얼 레벨 블루프린트처럼 씬과 함께 저장된다).
 *          그래서 문서 패널 기반(파일 · 상태 문서 모두 제 되돌리기 스택을 든다)을 쓰지 않고, 편집마다 오브젝트 상태를 찍어 씬의 Undo 에 올린다(`EditorTransaction::recordModify`, 인스펙터와 같은 길).
 *          캔버스는 그래프 문서 기반과 같은 `EditorNodeGraph` 를 멤버로 들어 모듈 사본 걸기 · 지우기 모으기 · 프레임 끝을 그 한 곳에서 받는다.
 *          노드 자리와 주석 상자도 컴포넌트에 실린다(언리얼 블루프린트가 노드 좌표 · Comment 를 애셋에 두는 것과 같다). 끌기 · 늘이기 · 자동 배치는 마우스를 놓을 때 한 편집으로 남는다.
 *          컴포넌트가 바깥에서 바뀌면(되돌리기, 인스펙터) 저장 목록의 서명이 달라지는 것으로 알아보고 모델을 다시 읽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/Model/EditorTextFieldDraft.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickEditSession.h"
#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"

namespace sw
{
    class GameObjectHandle;
} // namespace sw

namespace sw::editor
{
    /**
     * @class GimmickGraphPanel
     * @brief 선택한 오브젝트의 기믹를 그래프로 편집하는 창입니다.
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
            uint32 _nodeGraphID{ 0 };
        };
        /** @brief 이번 프레임에 캔버스에 잇는 배선 하나입니다(양 끝 핀이 모두 풀린 것만). */
        struct DrawnWire
        {
            uint32 _graphID{ 0 };
            uint32 _fromPin{ 0 };
            uint32 _toPin{ 0 };
            uint8  _bInvert{ SW_FALSE };
        };

        /**
         * @brief 회로를 다시 읽은 뒤 창 상태(캔버스 자리 · 고른 노드 · 폼 · 문제)를 맞춥니다.
         * @param selectedID 읽기 전에 고른 노드의 이름입니다. 그래프 번호는 읽을 때마다 1 부터 다시 매기므로 같은 회로면 이름으로 다시 찾고, 다른 오브젝트의 회로면 고름을 푼다.
         */
        void onReloaded( GimmickSyncResult sync, const hashed_string& selectedID );
        void refreshIssues();
        /** @brief 캔버스의 노드 자리를 모델에 싣고, 커밋하지 않은 배치(노드 자리 · 주석)가 있으면 마우스를 놓았을 때 한 편집으로 남깁니다. */
        void commitLayoutWhenReleased();
        /** @brief 주석 상자를 그리고(노드보다 먼저) 이름 바꾸기 · 보기 막대의 새 상자 요청을 편집으로 남깁니다. */
        void drawComments();

        // 그리기
        void drawToolbar();
        void drawCanvasArea();
        void drawNode( const GimmickGraphNode& node );
        void drawSidePanel();
        void drawNodeInspector();
        void drawWireSection();
        /** @brief 배선 폼의 포트 콤보입니다. @p bOutput 이면 출력 포트(From), 아니면 입력 포트(To) 목록이고 고르면 @p inoutChoice 를 바꾼다. */
        void drawPortCombo( bool bOutput, PortChoice& inoutChoice );
        void drawIssueSection();
        void handleCanvasInteractions();
        /** @brief 노드 추가 팝업이 열릴 때 묻는 노드 종류 목록입니다. 번호는 등록부 종류 목록의 자리다. */
        static void        collectAddKinds( vector<EditorGraphNodeKind>& outListKind );
        [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        /** @brief 핀 @p pinID 가 가리키는 포트 이름입니다. 노드나 포트가 없으면 nullptr 입니다. */
        [[nodiscard]] const hashed_string* findPinPort( uint32 pinID ) const;
        /** @brief 배선마다 양 끝 핀을 한 번 풀어 `_listDrawnWire` 와 `_uniqueLinkedPin` 을 다시 채웁니다(노드를 그리기 전). */
        void resolveWires();

        // 편집 — 모델을 고치고 컴포넌트에 쓰고 Undo 에 올린다
        void commitEdit( const utf8* pLabel );
        void editAddNode( const hashed_string& kind, const float2* pPosition );
        void editRemove( const EditorGraphRemoval& removal );
        /** @brief 노드를 비켜 복제합니다(Ctrl+D · 붙여 넣기). 한 편집으로 남깁니다. */
        void editDuplicate( const vector<uint32>& listNode, const float2& offset );
        /** @brief 캔버스 단축키 Ctrl+C · X · V · D 를 받습니다. 복사 버퍼에는 노드 번호를 둔다 — 붙여 넣기는 같은 회로의 그 노드를 복제한다. */
        void handleEditCommands();
        void editRemoveOrphanWires();
        void editConnect( uint32 fromNode, string_view fromPort, uint32 toNode, string_view toPort );
        void editRename( uint32 nodeID, const string& newID );
        void editSetParam( uint32 nodeID, string_view name, string_view value );
        void editSetTarget( uint32 nodeID, GameObjectHandle target );
        void editSetInvert( uint32 wireID, bool bInvert );

    private:
        GimmickGraphEditModel        _model;
        EditorNodeGraph              _nodeGraph;
        vector<EditorGraphNodeIssue> _listIssue;
        vector<DrawnWire>            _listDrawnWire;   ///< 프레임마다 `resolveWires` 가 채운다 — 저장 공간을 프레임 사이에 쓴다
        unordered_set<uint32>        _uniqueLinkedPin; ///< `_listDrawnWire` 의 양 끝 핀 번호. 핀마다 배선 전체를 훑지 않고 닿았는지 본다
        GimmickEditSession           _session;         ///< 편집하는 회로(핸들)와 읽기 · 쓰기
        PortChoice                   _formFrom;
        PortChoice                   _formTo;
        EditorTextFieldDraft         _textDraft; ///< 노드 id · 매개변수 칸의 초안(`EditorWidgets::drawCommittedText`)
        string                       _statusText;
        uint64                       _signature;
        uint32                       _selectedNode;
        uint8                        _bSeedComments  : 1; ///< 다음 그리기에서 주석 상자 자리를 데이터에서 캔버스로 넣는다(다시 읽은 뒤)
        uint8                        _bLayoutPending : 1; ///< 노드 · 주석 자리가 커밋한 내용과 달라졌을 수 있다 — 끌기가 끝나면 서명으로 한 번 확인해 커밋한다
    };
} // namespace sw::editor
