/**
 * @file RPGSystemsDemoComponent.h
 * @brief RPG 공용 규칙(주기 진행 · 챕터 · 직업 · 패시브 · 뽑기 · 부옵션 · 원소 반응 · 분대 버스트)의 시연입니다. 개발 명령 `rpg.*`(`Hub/Dev/RPGSystemsDemoDevEntries.cpp`)가 움직입니다.
 * @details 시나리오: `dev/game/automation/gameplay/rpg_systems.scenario.xml`(무대 maps/gameplay/rpg_systems).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBurst.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemOptionDef.h"
#include "Game/Framework/Runtime/Gameplay/Progression/GachaState.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/PassiveLoadout.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 규칙 데이터는 컴포넌트 칸이고 진행은 상태 칸이다(세이브 · 불러오기에 실린다). */
    REFLECT( Category = "FeatureDemo", DisplayName = "RPG Systems Demo", Tooltip = "Daily limits, chapters, jobs, passives, draws, reactions and squad burst driven by rpg.* dev commands" )
    class RPGSystemsDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit RPGSystemsDemoComponent( GameObject& owner );
        ~RPGSystemsDemoComponent() override;

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override { _burst.update( frameTime ); }

    private:
        PROPERTY( Category = "RPG", DisplayName = "Live Rules" )
        PeriodicProgressRules _liveRules{};
        PROPERTY( Category = "RPG", DisplayName = "Story Rules" )
        StoryRules _storyRules{};
        PROPERTY( Category = "RPG", DisplayName = "Job Rules" )
        JobTreeRules _jobRules{};
        PROPERTY( Category = "RPG", DisplayName = "Passive Rules" )
        PassiveRules _passiveRules{};
        PROPERTY( Category = "RPG", DisplayName = "Worn Passives", Tooltip = "Passives the worn gear gives" )
        vector<hashed_string> _listWornPassive{};
        PROPERTY( Category = "RPG", DisplayName = "Banner" )
        DrawBannerDef _banner{};
        PROPERTY( Category = "RPG", DisplayName = "Option Pool" )
        vector<ItemOptionDef> _listOptionDef{};
        PROPERTY( Category = "RPG", DisplayName = "Option Count", Min = 1 )
        int32 _optionCount{ 2 };
        PROPERTY( Category = "RPG", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "RPG", DisplayName = "Element Chart", Tooltip = "Shared affinity table (required)" )
        AssetRef<ElementChart> _elementChart{};
        PROPERTY( Category = "RPG", DisplayName = "Full Burst", Units = s )
        Duration _fullBurstDuration{ Duration::fromSeconds( 10 ) };

        BoundAssetRef<ElementChart> _pChart{};

        PROPERTY( RuntimeState )
        PeriodicProgress _live{};
        PROPERTY( RuntimeState )
        StoryRoster _story{};
        PROPERTY( RuntimeState )
        JobTree _job{};
        PROPERTY( RuntimeState )
        PassiveLoadout _passive{};
        PROPERTY( RuntimeState )
        GachaState _draw{};
        PROPERTY( RuntimeState )
        vector<RolledOption> _listRoll{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _optionRandom{};
        PROPERTY( RuntimeState )
        SquadBurst _burst{};
        PROPERTY( RuntimeState )
        SquadCover _cover{};
        PROPERTY( RuntimeState )
        hashed_string _aura{};
        PROPERTY( RuntimeState )
        hashed_string _lastReaction{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _idleTotal{ 0 };

        static constexpr StateFormatDesc kStateFormat{ "FDRS" };
    };
} // namespace sw
