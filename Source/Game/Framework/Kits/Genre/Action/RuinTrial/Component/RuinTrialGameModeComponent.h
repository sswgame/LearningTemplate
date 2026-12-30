/**
 * @file RuinTrialGameModeComponent.h
 * @brief 폐허 시련 키트(`Game_RuinTrial`)의 디렉터 — 장비를 고르고 한 판(`RuinTrialEncounter`)을 진행합니다.
 * @details 거인을 쓰러뜨리면 `Win`, 죽음이 한도를 넘으면 `Lose` 입니다. 흑백 화면(고스트 오브 쓰시마의 쿠로사와 모드)은 규칙이 아닌 화면 설정이라 디렉터가 듭니다.
 *          시나리오: `dev/game/automation/ruin_trial/`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/Component/PreparedMatchGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialEncounter.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RuinTrialCatalog;

    /**
     * @class RuinTrialGameModeComponent
     * @brief 준비(장비) → 시련 → 결과를 진행합니다.
     */
    REFLECT( Category = "RuinTrial", DisplayName = "Ruin Trial Game Mode", Tooltip = "3D soulslike trial: pick gear by weight, fight foes and a giant with stances, arts, mount, climb, standoff and soul recovery" )
    class SW_KIT_API RuinTrialGameModeComponent : public PreparedMatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit RuinTrialGameModeComponent( GameObject& owner );
        ~RuinTrialGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 준비 중에 장비를 다음 것으로 넘깁니다. */
        void cycleGear();
        /** @brief 이번 걸음의 명령입니다. 누름은 다음 갱신 한 번에만 씁니다. */
        void setCommand( const RuinTrialCommand& command ) { _command = command; }
        void toggleMonochrome() { _bMonochrome = _bMonochrome == SW_TRUE ? SW_FALSE : SW_TRUE; }

        // ---- 읽기 ----
        bool                      isMonochrome() const { return _bMonochrome == SW_TRUE; }
        const RuinTrialEncounter& getEncounter() const { return _encounter; }
        const RuinTrialCatalog*   findCatalog() const { return _pCatalog.get(); }
        int32                     getGear() const { return _gear; }

    protected:
        [[nodiscard]] bool startGame() override;
        [[nodiscard]] bool startEncounter() override;
        void               updateEncounter( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound{};

        BoundAssetRef<RuinTrialCatalog> _pCatalog;
        PROPERTY( CustomSave )
        RuinTrialEncounter _encounter;
        PROPERTY( NoSave )
        RuinTrialCommand _command;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _gear{ 0 };
        PROPERTY( NoSave )
        uint8                  _bMonochrome : 1;
        [[maybe_unused]] uint8 _reserved    : 7;
    };
} // namespace sw
