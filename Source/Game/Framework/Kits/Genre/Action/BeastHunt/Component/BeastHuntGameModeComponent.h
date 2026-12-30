/**
 * @file BeastHuntGameModeComponent.h
 * @brief 수렵 키트(`Game_BeastHunt`)의 디렉터 — 출발 준비(무기 · 방어구 · 식사 · 동행 수)와 사냥 한 판(`BeastHuntEncounter`)을 진행합니다.
 * @details 토벌(갈무리 뒤) · 포획이면 `Win`, 쓰러짐이 한도를 넘으면 `Lose` 로 끝냅니다. 시나리오: `dev/game/automation/beast_hunt/`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/Component/PreparedMatchGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntBoard.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCamp.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntEncounter.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BeastHuntCatalog;

    /** @brief 출발 준비에서 고르는 칸입니다. */
    ENUM()
    enum class BeastHuntChoice : uint8
    {
        Weapon = 0,
        Loadout,
        Meal,
        Allies,
    };

    /**
     * @class BeastHuntGameModeComponent
     * @brief 준비 → 사냥 → 결과를 진행합니다.
     */
    REFLECT( Category = "BeastHunt", DisplayName = "Beast Hunt Game Mode", Tooltip = "Hunts one large beast: pick a weapon, armor set, meal and helpers, then break parts, mount, trap, capture or slay and carve" )
    class SW_KIT_API BeastHuntGameModeComponent : public PreparedMatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit BeastHuntGameModeComponent( GameObject& owner );
        ~BeastHuntGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 준비 칸 @p choice 를 다음 값으로 넘깁니다. 사냥 중에는 아무것도 하지 않습니다. */
        void cycleChoice( BeastHuntChoice choice );
        /** @brief 준비 중에 캠프 말판을 폅니다. 끝난 판이면 새로 놓습니다. */
        void openBoard();
        void closeBoard() { _bBoard = SW_FALSE; }
        void moveBoardCursor( int32 stepX, int32 stepY );
        void confirmBoard();
        void endBoardTurn();
        /** @brief 고른 식사를 야영지 재료로 요리합니다. 사냥 중에는 아무것도 하지 않습니다. */
        void cookMeal();
        /** @brief 이번 걸음의 명령입니다. 누름은 다음 갱신 한 번에만 씁니다. */
        void setCommand( const BeastHuntCommand& command ) { _command = command; }

        // ---- 읽기 ----
        const BeastHuntEncounter& getEncounter() const { return _encounter; }
        const BeastHuntCatalog*   findCatalog() const { return _pCatalog.get(); }
        const BeastHuntBuild&     getBuild() const { return _build; }
        const BeastHuntCamp&      getCamp() const { return _camp; }
        bool                      isBoardOpen() const { return isPreparing() && _bBoard == SW_TRUE; }
        const BeastHuntBoard&     getBoard() const { return _board; }

    protected:
        [[nodiscard]] bool startGame() override;
        /** @brief 고른 것으로 사냥을 시작합니다. 요리가 필요한 식사를 요리해 두지 않았으면 시작하지 않습니다. */
        [[nodiscard]] bool startEncounter() override;
        void               updateEncounter( GameSeconds frameTime ) override;
        /** @brief 말판을 펴 둔 동안은 자동 플레이가 출발하지 않습니다(시간도 흘리지 않는다). */
        bool canAutoDepart() const override { return _bBoard == SW_FALSE; }
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 걸음 뒤의 일(소리 · 결과 로그 · 끝내기)을 합니다. */
        FUNCTION( TestCallable )
        void settle( float32 quarryHealth, float32 hunterHealth, int32 roarCount );
        /** @brief 포효(분노 · 도주 · 영역 다툼) 횟수입니다. */
        FUNCTION( TestCallable )
        int32 countRoars() const;
        void  saveCamp() const;

    private:
        PROPERTY( Required, Category = "Hunt", DisplayName = "Monster", Tooltip = "Monster id in the hunt catalog" )
        hashed_string _monster{};
        PROPERTY( Required, Category = "Hunt", DisplayName = "Loot Tables", Tooltip = "Loot catalog holding the carve and capture tables" )
        AssetRef<LootCatalog> _lootPath{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Roar Sound" )
        hashed_string _roarSound{};

        BoundAssetRef<BeastHuntCatalog> _pCatalog;
        BoundAssetRef<LootCatalog>      _pLoot;
        PROPERTY( CustomSave )
        BeastHuntEncounter _encounter;
        PROPERTY( CustomSave )
        BeastHuntBuild _build;
        PROPERTY( CustomSave )
        BeastHuntBoard _board;
        PROPERTY( NoSave )
        BeastHuntCamp _camp; ///< 플랫폼 저장 파일이 정본이라 판 상태 바이트에 싣지 않는다
        PROPERTY( NoSave )
        BeastHuntCommand _command;
        PROPERTY( RuntimeState )
        uint8                  _bBoard   : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
