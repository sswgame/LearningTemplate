/**
 * @file SRPGBattleHUDViewModel.h
 * @brief 택틱스 SRPG 판의 HUD 문서가 보이는 글입니다 — 작전 · 턴 · 자금 · 배속, 커서 밑 유닛, 계통도(개발 분기) 화면, 뽑기 화면, 승패. 뷰 컴포넌트는 `show` 만 부르고 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SRPGGameModeComponent;

    /** @brief HUD 위에 여는 화면입니다. 커서 컴포넌트의 화면 액션이 이 차례로 넘긴다(`Count` 다음은 `None`). */
    enum class SRPGBattleHUDScreen : uint8
    {
        None = 0,
        DevelopTree, ///< 계통도: 고른(없으면 커서 밑, 그도 없으면 첫) 유닛의 기체와 개발 분기
        Draw,        ///< 뽑기: 값 · 자금 · 명단 수 · 뽑은 횟수
        Count
    };

    /** @class SRPGBattleHUDViewModel @brief 택틱스 SRPG 판의 HUD 뷰모델입니다. 게임 스레드만. */
    REFLECT( DisplayName = "SRPG Battle HUD View Model" )
    class SW_KIT_CLIENT_API SRPGBattleHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /**
         * @brief 디렉터의 지금 값을 넣습니다. 같은 글이면 알리지 않는다. 열린 판에서만 부른다.
         * @return 계통도에 적은 개발 분기 수입니다(화면이 닫혀 있어도 센다 — 감시 값이 읽는다).
         */
        int32 show( const SRPGGameModeComponent& director, const int2& cursor, SRPGBattleHUDScreen screen );

    private:
        PROPERTY( DisplayName = "Status" )
        string _status{}; ///< 작전 · 턴 · 자금 · 배속
        PROPERTY( DisplayName = "Unit" )
        string _unit{}; ///< 커서 밑 유닛의 이름 · HP · EN · 기력과 사기 단계
        PROPERTY( DisplayName = "Develop Tree 1" )
        string _developTree1{}; ///< 계통도: 지금 기체와 기체 레벨
        PROPERTY( DisplayName = "Develop Tree 2" )
        string _developTree2{}; ///< 계통도: 첫 개발 분기
        PROPERTY( DisplayName = "Develop Tree 3" )
        string _developTree3{}; ///< 계통도: 둘째 개발 분기
        PROPERTY( DisplayName = "Draw Text" )
        string _drawText{};
        PROPERTY( DisplayName = "Auto Visibility" )
        WidgetVisibility _autoVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Develop Tree Visibility" )
        WidgetVisibility _developTreeVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Draw Visibility" )
        WidgetVisibility _drawVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Win Visibility" )
        WidgetVisibility _winVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lose Visibility" )
        WidgetVisibility _loseVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
