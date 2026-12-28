/**
 * @file FightingHUDViewModel.h
 * @brief 격투 HUD 문서가 보이는 값(두 쪽 체력 · 파워 게이지 · 라운드 승 · 남은 시간 · 결과)입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FightingHUDViewModel
     * @brief 격투 HUD 의 뷰모델입니다. `FightingViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 결과 글은 문서가 들고(번역 키) 여기는 보임만 정합니다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Fighting HUD View Model" )
    class SW_KIT_CLIENT_API FightingHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Player Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _playerHealthRatio{ 1.0f }; ///< 두 쪽 체력 비율(0..1)입니다
        PROPERTY( DisplayName = "Opponent Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _opponentHealthRatio{ 1.0f };
        PROPERTY( DisplayName = "Player Meter Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _playerMeterRatio{ 0.0f }; ///< 두 쪽 파워 게이지 비율(0..1)입니다. 게이지가 없는 대전이면 0 입니다
        PROPERTY( DisplayName = "Opponent Meter Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _opponentMeterRatio{ 0.0f };
        PROPERTY( DisplayName = "Player Rounds" )
        int32 _playerRounds{ 0 }; ///< 두 쪽 라운드 승입니다
        PROPERTY( DisplayName = "Opponent Rounds" )
        int32 _opponentRounds{ 0 };
        PROPERTY( DisplayName = "Seconds Remaining" )
        int32 _secondsRemaining{ 0 }; ///< 라운드의 남은 시간(초)입니다. 보이는 값은 올린 정수다
        PROPERTY( DisplayName = "Training Visibility" )
        WidgetVisibility _trainingVisibility{ WidgetVisibility::Collapsed }; ///< 훈련 대전이면 훈련 표지를 보입니다
        PROPERTY( DisplayName = "Draft Text" )
        string _draftText{}; ///< 밴픽 안내 줄입니다. 밴픽이 아니면 빈 글입니다
    };
} // namespace sw
