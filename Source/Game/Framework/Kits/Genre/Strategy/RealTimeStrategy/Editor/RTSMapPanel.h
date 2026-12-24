/**
 * @file RTSMapPanel.h
 * @brief RTS Map 패널입니다 — 열린 교전 씬의 지도를 칸 격자로 그리고, 누른 칸에 붓(놓기 · 지우기 · 시작 지점)을 적용합니다.
 */
#pragma once
#include "Editor/Common/GUI/Panel/EditorPanel.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Editor/Model/RTSMapViewModel.h"

namespace sw::editor
{
    /**
     * @class RTSMapPanel
     * @brief RealTimeStrategy 키트의 에디터 확장 패널입니다. 판단은 `RTSMapViewModel` 이고 이 패널은 그리기만 합니다.
     */
    class RTSMapPanel final : public EditorPanel
    {
    public:
        static constexpr const utf8* kPanelID    = "rts.map";
        static constexpr const utf8* kPanelTitle = "RTS Map";

        RTSMapPanel();

        const utf8* getPanelTitle() const override { return kPanelTitle; }

    protected:
        void drawContent() override;

    private:
        void drawReload();
        void drawBrush();
        void drawGrid();

    private:
        RTSMapViewModel _viewModel;
        RTSMapViewState _viewState;
    };
} // namespace sw::editor
