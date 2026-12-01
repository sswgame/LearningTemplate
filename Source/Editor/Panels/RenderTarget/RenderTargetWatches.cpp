/**
 * @file RenderTargetWatches.cpp
 * @brief 렌더 타깃 패널의 자동화 감시 값입니다 — `Editor.RenderTarget*`.
 * @details 감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Panels/RenderTarget/RenderTargetPanel.h"

#include "Engine/Renderer/Frame/View/RenderPresentCounter.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 렌더 타깃 창 값 하나를 읽습니다. 열려 있지 않으면 값을 내지 않으며, 픽셀 값은 읽은 적이 없으면 내지 않습니다. */
        [[nodiscard]] bool readRenderTargetPanelValue( uint32 which, AutomationWatchValue& outValue )
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( __func__ );
            const RenderTargetPanel*            pPanel  = pPanels != nullptr ? pPanels->findPanel<RenderTargetPanel>() : nullptr;
            if ( pPanel == nullptr || pPanel->isOpen() == false )
                return false;
            switch ( which )
            {
                case 0:
                {
                    outValue.setNumber( pPanel->hasSnapshot() ? 1.0 : 0.0 );
                    break;
                }
                case 1:
                {
                    outValue.setNumber( pPanel->isSelectedDepth() ? 1.0 : 0.0 );
                    break;
                }
                case 2:
                {
                    outValue.setEnum( pPanel->getChannel() );
                    break;
                }
                case 3:
                {
                    outValue.setNumber( pPanel->isDepthLinearized() ? 1.0 : 0.0 );
                    break;
                }
                case 5:
                {
                    outValue.setNumber( static_cast<float64>( pPanel->getSelectedPassUseCount() ) );
                    break;
                }
                case 6:
                {
                    outValue.setNumber( static_cast<float64>( pPanel->getHistogramCount() ) );
                    break;
                }
                case 7:
                {
                    outValue.setNumber( pPanel->isValueRangeFixed() ? 1.0 : 0.0 );
                    break;
                }
                default:
                {
                    if ( pPanel->hasProbedPixel() == false )
                        return false;
                    outValue.setNumber( static_cast<float64>( pPanel->getProbedPixel()._x ) );
                    break;
                }
            }
            return true;
        }

        [[nodiscard]] bool readRenderTargetSnapshotReady( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 0, outValue );
        }

        /** @brief `Editor.RenderTargetSnapshotReady` 의 활동 수, 곧 그린 프레임 수입니다. 되읽기는 GPU 가 프레임을 넘겨야 도착하므로 그리기가 멈추면 스냅숏도 오지 않는다. */
        [[nodiscard]] uint64 readRenderTargetActivity( const GameObjectManager* /*pManager*/ )
        {
            return RenderPresentCounter::read();
        }

        [[nodiscard]] bool readRenderTargetSelectedDepth( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 1, outValue );
        }

        [[nodiscard]] bool readRenderTargetChannel( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 2, outValue );
        }

        [[nodiscard]] bool readRenderTargetLinearized( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 3, outValue );
        }

        [[nodiscard]] bool readRenderTargetPixelRed( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 4, outValue );
        }

        [[nodiscard]] bool readRenderTargetPassUses( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 5, outValue );
        }

        [[nodiscard]] bool readRenderTargetHistogramCount( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 6, outValue );
        }

        [[nodiscard]] bool readRenderTargetFixedRange( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            return readRenderTargetPanelValue( 7, outValue );
        }
    } // namespace

    SW_AUTOMATION_WALL_WATCH( editorRenderTargetSnapshotReady, "Editor.RenderTargetSnapshotReady", "1 when the Render Targets panel holds a CPU snapshot of the picked target",
                              &readRenderTargetSnapshotReady, &readRenderTargetActivity, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetSelectedDepth, "Editor.RenderTargetSelectedDepth", "1 when the Render Targets panel shows a depth attachment",
                         &readRenderTargetSelectedDepth, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetChannel, "Editor.RenderTargetChannel", "RenderTargetChannel name of the channel the Render Targets panel shows",
                         &readRenderTargetChannel, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetLinearized, "Editor.RenderTargetLinearized", "1 when the Render Targets panel linearizes depth",
                         &readRenderTargetLinearized, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetPixelRed, "Editor.RenderTargetPixelRed",
                         "First channel (depth for a depth target) of the pixel last read under the mouse in the Render Targets panel; no value before one is read",
                         &readRenderTargetPixelRed, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetPassUses, "Editor.RenderTargetPassUses", "Passes that write plus passes that read the target the Render Targets panel shows (producers and consumers)",
                         &readRenderTargetPassUses, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetHistogramCount, "Editor.RenderTargetHistogramCount", "Values counted in the histogram of the Render Targets panel snapshot (0 without one)",
                         &readRenderTargetHistogramCount, Render );
    SW_AUTOMATION_WATCH( editorRenderTargetFixedRange, "Editor.RenderTargetFixedRange", "1 when the Render Targets panel shows a fixed value range",
                         &readRenderTargetFixedRange, Render );
} // namespace sw::editor
