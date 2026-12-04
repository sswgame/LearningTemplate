/**
 * @file MonsterHuntHUDViewModel.h
 * @brief 몬스터 사냥 HUD 문서가 보이는 값(보상 · 체력 · 스태미나 · 오일 · 독성 · 단서 · 단계마다의 묶음 보임)입니다 — `MonsterHuntAvatarComponent` 는 세터만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Presentation/UIViewModel.h"
#include "Engine/Presentation/WidgetVisibility.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Component/MonsterHuntGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MonsterHuntHUDViewModel
     * @brief 몬스터 사냥 HUD 의 뷰모델입니다. `MonsterHuntAvatarComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서에 있다(키트 코드는 글을 짓지 않는다) — 단계마다 보이는 위젯 묶음의 보임과 수만 낸다.
     *          세터는 값이 같으면 알리지 않으므로 매 프레임 불러도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Monster Hunt HUD View Model" )
    class SW_KIT_CLIENT_API MonsterHuntHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY();

        MonsterHuntHUDViewModel();
        ~MonsterHuntHUDViewModel() override;

        const TypeInfo* getTypeInfo() const override;

        /** @brief 이 단계의 위젯 묶음만 보이게 합니다. 판이 끝났으면(@p result 가 `Ongoing` 이 아니면) 결과 묶음만 보입니다. */
        void setPhase( MonsterHuntPhase phase, MatchResult result );
        void setReward( int32 reward );
        /** @brief 사냥꾼의 HP 와 스태미나(보이는 정수)입니다. */
        void setHunter( int32 hp, int32 stamina );
        /** @brief 괴물의 HP 와 약점을 아는지입니다. */
        void setMonster( int32 hp, bool bWeaknessKnown );
        /** @brief 바른 오일의 남은 적중 수와 독성(보이는 정수)입니다. */
        void setAlchemy( int32 oilHits, int32 toxicity );
        /** @brief 남은 스킬 점수와 표식 위력(%)입니다. */
        void setSkills( int32 skillPoints, int32 signIntensity );
        /** @brief 찾은 단서 수와 지금 감각 안의 단서가 있는지입니다. */
        void setClues( int32 foundCount, bool bNearby );

    private:
        PROPERTY( DisplayName = "Reward" )
        int32 _reward{ 0 };
        PROPERTY( DisplayName = "Hunter HP" )
        int32 _hunterHP{ 0 };
        PROPERTY( DisplayName = "Stamina" )
        int32 _stamina{ 0 };
        PROPERTY( DisplayName = "Monster HP" )
        int32 _monsterHP{ 0 };
        PROPERTY( DisplayName = "Oil Hits" )
        int32 _oilHits{ 0 };
        PROPERTY( DisplayName = "Toxicity" )
        int32 _toxicity{ 0 };
        PROPERTY( DisplayName = "Skill Points" )
        int32 _skillPoints{ 0 };
        PROPERTY( DisplayName = "Sign Intensity" )
        int32 _signIntensity{ 0 };
        PROPERTY( DisplayName = "Found Clues" )
        int32 _foundClueCount{ 0 };
        PROPERTY( DisplayName = "Haggle Visibility" )
        WidgetVisibility _haggleVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Investigate Visibility" )
        WidgetVisibility _investigateVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Sense Visibility" )
        WidgetVisibility _senseVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Hunt Visibility" )
        WidgetVisibility _huntVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Weakness Visibility" )
        WidgetVisibility _weaknessVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Victory Visibility" )
        WidgetVisibility _victoryVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Defeat Visibility" )
        WidgetVisibility _defeatVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
