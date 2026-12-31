/**
 * @file RenderTargetWatches.cpp
 * @brief 렌더 타깃 패널의 자동화 감시 값입니다 — `Editor.RenderTarget*`.
 * @details 감시 값 레지스트리(`Dev/Tools/Automation/Interface/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 합니다. 창이 열려 있지 않으면 값을 내지 않습니다.
 */
#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/RenderTargetPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 마우스 아래에서 마지막으로 읽은 픽셀의 첫 채널입니다. 읽은 적이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetRenderTargetPixelRed( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return EditorPanelWatch::readPanel<RenderTargetPanel>( [&outValue]( const RenderTargetPanel& panel )
            {
                if ( panel.hasInspectedPixel() == false )
                    return false;
                outValue = static_cast<float64>( panel.getInspectedPixel()._x );
                return true;
            } );
        }
    } // namespace

    SW_AUTOMATION_WALL_WATCH( editorRenderTargetSnapshotReady, "Editor.RenderTargetSnapshotReady", "1 when the Render Targets panel holds a CPU snapshot of the picked target",
                              (&EditorPanelWatch::readGetter<RenderTargetPanel, &RenderTargetPanel::hasSnapshot>), &AutomationWatchUtil::readCounterActivity<RenderPresentCounter>, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetSelectedDepth, "Editor.RenderTargetSelectedDepth", "1 when the Render Targets panel shows a depth attachment",
                               RenderTargetPanel, &RenderTargetPanel::isSelectedDepth, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetChannel, "Editor.RenderTargetChannel", "RenderTargetChannel name of the channel the Render Targets panel shows",
                               RenderTargetPanel, &RenderTargetPanel::getChannel, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetLinearized, "Editor.RenderTargetLinearized", "1 when the Render Targets panel linearizes depth",
                               RenderTargetPanel, &RenderTargetPanel::isDepthLinearized, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetPixelRed, "Editor.RenderTargetPixelRed",
                         "First channel (depth for a depth target) of the pixel last read under the mouse in the Render Targets panel; no value before one is read",
                         &tryGetRenderTargetPixelRed, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetPassUses, "Editor.RenderTargetPassUses", "Passes that write plus passes that read the target the Render Targets panel shows (producers and consumers)",
                               RenderTargetPanel, &RenderTargetPanel::getSelectedPassUseCount, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetHistogramCount, "Editor.RenderTargetHistogramCount", "Values counted in the histogram of the Render Targets panel snapshot (0 without one)",
                               RenderTargetPanel, &RenderTargetPanel::getHistogramCount, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetFixedRange, "Editor.RenderTargetFixedRange", "1 when the Render Targets panel shows a fixed value range",
                               RenderTargetPanel, &RenderTargetPanel::isValueRangeFixed, Render );
    SW_AUTOMATION_PANEL_WATCH( editorRenderTargetPassOutputCount, "Editor.RenderTargetPassOutputCount", "Images the Render Targets panel shows for the outputs of one pass (0 while it shows a single target)",
                               RenderTargetPanel, &RenderTargetPanel::getPassOutputCount, Render );
} // namespace sw::editor
