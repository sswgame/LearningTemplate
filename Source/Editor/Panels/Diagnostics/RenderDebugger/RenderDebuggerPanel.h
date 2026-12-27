/**
 * @file RenderDebuggerPanel.h
 * @brief 렌더 디버거 창 — 프레임 디버거 · 렌더 그래프 그림 · 버퍼 보기 · 가림과 스트리밍 · 보이는 메시와 머티리얼 · 머티리얼 변경을 탭으로 봅니다(유니티 Frame Debugger · Rendering Debugger, 언리얼 RDG Insights 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Workspace/Selection/ListSelection.h"
#include "Editor/Panels/Diagnostics/RenderDebugger/Model/RenderDebuggerViewModel.h"

namespace sw::editor
{
    /**
     * @class RenderDebuggerPanel
     * @brief 파일 머리말 참고. 값과 명령은 `RenderDebuggerViewModel` 이 맡고 이 창은 그리기만 한다(MVVM 계약).
     * @details 프레임 디버거가 멈춘 지점의 그림은 렌더 타깃 창(`RenderTargetPanel`)과 게임 뷰가 보인다 — 렌더러가 그 지점 뒤의 씬 드로우를 내지 않는다.
     */
    class RenderDebuggerPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다(등록 · 조회 · `panel.focus`). */
        static constexpr const utf8* kPanelID     = "render_debugger";
        static constexpr int32       kNoStopEvent = -1; ///< `getStopEventIndex` 의 "멈춤 없음"

        /** @brief 도구 창이라 닫힌 채로 시작합니다. */
        RenderDebuggerPanel();
        ~RenderDebuggerPanel() override = default;

        const utf8* getPanelTitle() const override { return "Render Debugger"; }
        /** @brief 노드 편집기 문맥을 놓습니다. 프레임 디버거는 끈다 — 창이 닫혀도 렌더러가 드로우를 건너뛰면 안 된다. */
        void shutdown() override;

        // ------------------------------------------------------------------------------
        // 테스트 감시 값(`RenderDebuggerWatches.cpp`)
        // ------------------------------------------------------------------------------
        /** @brief 지금 탭입니다. */
        RenderDebuggerTab getTab() const { return _pState != nullptr ? _pState->_tab : RenderDebuggerTab::FrameDebugger; }
        /** @brief 프레임 디버거 기록 수입니다. */
        uint32 getEventCount() const { return _pState != nullptr ? static_cast<uint32>( _pState->_listEvent.size() ) : 0u; }
        /** @brief 멈춤 지점의 기록 번호입니다(없으면 -1 — 전체 프레임 · 꺼짐). */
        int32 getStopEventIndex() const;
        /** @brief 고른 그래프의 패스 수입니다. */
        uint32 getGraphPassCount() const;
        /** @brief 지난 프레임에 캔버스에 그린 패스 노드 수입니다. */
        uint32 getDrawnGraphNodeCount() const { return _drawnGraphNodeCount; }
        /** @brief 버퍼 목록 수입니다. */
        uint32 getBufferCount() const { return _pState != nullptr ? static_cast<uint32>( _pState->_listBuffer.size() ) : 0u; }
        /** @brief 고른 버퍼를 읽어 표가 있으면 행 수, 아니면 0 입니다. */
        uint32 getBufferRowCount() const;

        /** @brief 보이는 메시 · 머티리얼 표의 줄 수입니다. */
        uint32 getVisibleBatchCount() const { return _pState != nullptr ? static_cast<uint32>( _pState->_stats._listMesh.size() + _pState->_stats._listMaterial.size() ) : 0u; }

    protected:
        void drawContent() override;

        /** @brief 창을 닫으면 프레임 디버거를 끕니다(`RenderDebuggerViewModel::hideView`). */
        void onPanelClosed() override { _viewModel.hideView(); }

        /** @brief 다른 탭 뒤로 가려져도 닫힌 것과 같이 끕니다. */
        void onPanelCollapsed() override { _viewModel.hideView(); }

    private:
        void drawFrameDebuggerTab();
        void drawEventDetail( const FrameDebugDrawEvent& event );
        void drawRenderGraphTab();
        void drawGraphCanvas( const RenderGraphSnapshot& graph );
        void drawBuffersTab();
        void drawOcclusionTab();
        void drawVisibleSceneTab();
        void drawMaterialChangesTab();
        /** @brief 탭 하나를 열고, 고른 탭이면 @p pDrawTab 으로 내용을 그리며 그 탭이 바뀌었으면 ViewModel 에 알립니다. */
        void drawTab( const utf8* pLabel, const utf8* pMark, RenderDebuggerTab tab, void ( RenderDebuggerPanel::*pDrawTab )() );

    private:
        RenderDebuggerViewModel    _viewModel;
        const RenderDebuggerState* _pState; ///< 이번 프레임 `gather` 의 값(ViewModel 이 든다 — 다음 gather 까지 유효)
        EditorNodeGraph            _nodeGraph;
        uint32                     _placedLayoutSerial;  ///< 노드를 마지막으로 놓은 배치 번호(`RenderDebuggerState::_layoutSerial`) — 바뀌면 다시 놓는다
        uint32                     _drawnGraphNodeCount; ///< 지난 프레임에 그린 노드 수
        ListSelection              _selectedEvent;       ///< 자세히 보는 기록 번호
        vector<string>             _listBufferCell;      ///< 버퍼 표 한 줄의 칸 글(`BufferViewLayout::formatRow`). 프레임 사이에 저장 공간을 다시 쓴다
    };
} // namespace sw::editor
