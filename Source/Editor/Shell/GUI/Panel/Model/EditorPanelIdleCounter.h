/**
 * @file EditorPanelIdleCounter.h
 * @brief 급하지 않은 패널이 이번 프레임에 지난 그림을 그대로 내도 되는지 정하는 프레임 판정입니다. ImGui 를 모릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw::editor
{
    /**
     * @class EditorPanelIdleCounter
     * @brief 사용자가 아무것도 하지 않는 프레임이 이어졌는지를 셉니다(`EditorPanelCollectionSubsystem::drawOpenPanels` 가 프레임마다 한 번 알린다).
     * @details 유니티 `EditorWindow.OnInspectorUpdate`(초당 10 번), 언리얼 Slate 의 무효화 패널과 같은 자리다. 입력이 있는 프레임과 그 뒤 몇 프레임은 모든 패널을 다시 그려 누른 결과가
     *          늦게 보이지 않고, 조용한 동안(플레이 · 시뮬레이션이 도는 동안)만 패널마다 창 예산(`EditorRefreshBudget::refillOnce`)으로 뜸하게 그린다.
     */
    class SW_EDITOR_API EditorPanelIdleCounter
    {
    public:
        /** @brief 이번 프레임의 화면 상태입니다(`EditorChrome::readPanelRefreshInputs`). */
        struct Inputs
        {
            uint32 _focusedWindowID{ 0 };  ///< 포커스 창의 뿌리 창 id. 바뀌면 두 창의 강조가 모두 바뀐다
            int32  _fontTextureID{ 0 };    ///< 글꼴 아틀라스 텍스처의 번호. 바뀌면 지난 그림이 가리키는 텍스처가 곧 사라진다
            bool   _bInteracting{ false }; ///< 입력이 들어왔거나, 잡은 항목 · 열린 팝업이 있다
        };

        EditorPanelIdleCounter();

        /** @brief 패널을 그리기 전에 이번 프레임의 상태를 알립니다. */
        void beginFrame( const Inputs& inputs );
        /** @brief 조용한 프레임이 충분히 이어져 지난 그림을 그대로 내도 되면 true 입니다. 처음 몇 프레임은 false 입니다. */
        [[nodiscard]] bool canKeepContent() const;

    private:
        Inputs _last;
        uint32 _quietFrameCount; ///< 마지막 변화 뒤 이어진 조용한 프레임 수(판정에 필요한 만큼에서 멈춘다)
    };
} // namespace sw::editor
