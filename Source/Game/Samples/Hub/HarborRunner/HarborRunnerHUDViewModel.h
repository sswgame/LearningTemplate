/**
 * @file HarborRunnerHUDViewModel.h
 * @brief 항구 심부름꾼 HUD 문서(`game/ui/harbor_runner/hud.ui.xml`)가 보이는 값입니다 — 디렉터가 값을 넣고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HarborRunnerHUDViewModel
     * @brief 심부름 HUD 의 뷰모델입니다. `HarborRunnerGameModeComponent` 가 소유하고 `IHUDViewModelBinder` 로 겁니다(UI 를 모른다 — 전용 서버도 짓는다). 게임 스레드만.
     */
    REFLECT( DisplayName = "Harbor Runner HUD View Model" )
    class HarborRunnerHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 지금 단계의 글(퀘스트 단계의 `text` — 글 위젯이 현지화 키로 푼다), 남은 시간(초), 수배 단계, 남은 다시 하기 횟수를 넣습니다. */
        void setMission( string_view objective, int32 timeLeft, int32 wantedLevel, int32 retriesLeft );
        /** @brief 미행 경고(너무 붙음 · 너무 멂)와 다시 하기 대기를 보입니다. */
        void setWarnings( bool bTooClose, bool bTooFar, bool bRetrying );
        /** @brief 판의 결과를 보입니다. 도는 판이면 둘 다 접습니다. */
        void setResult( MatchResult result );

    private:
        PROPERTY( DisplayName = "Objective", Tooltip = "Text of the current quest stage (localization key)" )
        string _objective{};
        PROPERTY( DisplayName = "Time Left", Tooltip = "Seconds left of the current stage (0 without a limit)" )
        int32 _timeLeft{ 0 };
        PROPERTY( DisplayName = "Wanted Level" )
        int32 _wantedLevel{ 0 };
        PROPERTY( DisplayName = "Retries Left" )
        int32 _retriesLeft{ 0 };
        PROPERTY( DisplayName = "Too Close Visibility" )
        WidgetVisibility _tooCloseVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Too Far Visibility" )
        WidgetVisibility _tooFarVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Retry Visibility" )
        WidgetVisibility _retryVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Win Visibility" )
        WidgetVisibility _winVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lose Visibility" )
        WidgetVisibility _loseVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
