/**
 * @file AnimationRewindPanel.h
 * @brief 애니메이션 되감기 창 — 기록을 켜고, 고른 캐릭터의 기록을 시간 막대로 훑으며 뼈대(디버그 드로우) · 상태 · 알림 · 커브 · 루트 모션을 봅니다.
 * @details 언리얼 Rewind Debugger 에 해당합니다. 훑으면 PIE 를 멈추고 씬의 애니메이션을 기록된 시각으로 겁니다. "Resume" 이 되감기를 풀고 플레이를 잇습니다.
 *          기록기 읽기와 명령은 `AnimationRewindViewModel` 이 하고 이 창은 `AnimationRewindViewState` 만 그립니다(MVVM 계약).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationRewindViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/Widget/Model/EditorTimelineState.h"

namespace sw::editor
{
    /** @brief 애니메이션 되감기 도구 창입니다. */
    class AnimationRewindPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "animation_rewind";

        AnimationRewindPanel();
        ~AnimationRewindPanel() override = default;

        const utf8* getPanelTitle() const override { return "Animation Rewind"; }

    protected:
        void drawContent() override;

    private:
        /** @brief 켜기 · 창 길이 · 상태 줄입니다. */
        void drawRecordingControls();
        /** @brief 시간 막대 — 끌면 멈추고 되감는다. */
        void drawTimeline();
        /** @brief 고른 트랙의 그 시각 프레임(상태 · 층별 재생 · 알림 · 커브 · 루트 모션)입니다. */
        void drawFrame() const;
        /** @brief 층(몸 부위)마다의 마스크 · 가중치 · 클립 · 섞임 진행 표입니다. 게임이 도는 중이면 끌지 않는 한 가장 늦은 프레임이 보인다. */
        static void drawLayers( const AnimationDebugState& state );

    private:
        AnimationRewindViewModel _viewModel;
        AnimationRewindViewState _viewState;       ///< 프레임마다 `gather` 가 채운다
        EditorTimelineState      _timelineState;   ///< 시간 막대(`EditorTimeline` 눈금자)의 입력 칸 상태
        float32                  _scrubSecondsAgo; ///< 시간 막대 값(가장 늦은 기록에서 몇 초 전)
        uint8                    _bDrawSkeleton : 1;
        uint8                    _bAllTracks    : 1; ///< 고른 것만이 아니라 기록된 모든 뼈대를 그린다
        [[maybe_unused]] uint8   _reserved      : 6;
    };
} // namespace sw::editor
