/**
 * @file RenderDebuggerWatches.cpp
 * @brief 렌더 디버거 창의 자동화 감시 값입니다 — `Editor.RenderDebugger*`(시나리오 `editor.render_debugger`). 창이 열려 있지 않으면 값을 내지 않습니다.
 * @details 렌더 스레드가 프레임 경계에서 공개하는 값(기록 · 그래프 사본 · 버퍼 목록 · 읽기)은 그린 프레임을 따라 오므로 벽시계 감시 값(`SW_AUTOMATION_WALL_WATCH`)이고
 *          활동 수는 그린 프레임 수다 — 그리기가 멈추면 값도 오지 않는다(렌더 타깃 창 감시 값과 같다).
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Diagnostics/RenderDebugger/RenderDebuggerPanel.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 렌더 스레드가 공개하는 값의 활동 수 — 그린 프레임 수입니다. */
        [[nodiscard]] uint64 getRenderDebuggerActivity( const GameObjectManager* /*pManager*/ )
        {
            return RenderPresentCounter::read();
        }
    } // namespace

    SW_AUTOMATION_PANEL_WATCH( editorRenderDebuggerTab, "Editor.RenderDebuggerTab", "RenderDebuggerTab name of the tab the Render Debugger panel shows",
                               RenderDebuggerPanel, &RenderDebuggerPanel::getTab, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerEvents, "Editor.RenderDebuggerEvents", "Main-view scene draws the frame debugger recorded in the last published frame",
                              (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getEventCount>), &getRenderDebuggerActivity, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerStopEvent, "Editor.RenderDebuggerStopEvent",
                              "Recorded draw the frame debugger stops at (0 = first); -1 while it records the whole frame or is off", (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getStopEventIndex>),
                              &getRenderDebuggerActivity, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerGraphPasses, "Editor.RenderDebuggerGraphPasses", "Passes of the render graph capture the Render Debugger panel shows",
                              (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getGraphPassCount>), &getRenderDebuggerActivity, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerGraphNodes, "Editor.RenderDebuggerGraphNodes", "Pass nodes the Render Debugger graph canvas drew last frame (must equal the passes)",
                              (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getDrawnGraphNodeCount>), &getRenderDebuggerActivity, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerBuffers, "Editor.RenderDebuggerBuffers", "Frame graph buffers (RenderGraphImportedResourceTable) the Render Debugger panel lists",
                              (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getBufferCount>), &getRenderDebuggerActivity, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerBufferRows, "Editor.RenderDebuggerBufferRows", "Rows of the buffer the Render Debugger panel read back (0 before the read arrives)",
                              (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getBufferRowCount>), &getRenderDebuggerActivity, Render );
    SW_AUTOMATION_WALL_WATCH( editorRenderDebuggerVisibleBatches, "Editor.RenderDebuggerVisibleBatches", "Mesh and material rows of the main view the Render Debugger panel lists",
                              (&EditorPanelWatch::readGetter<RenderDebuggerPanel, &RenderDebuggerPanel::getVisibleBatchCount>), &getRenderDebuggerActivity, Render );
} // namespace sw::editor
