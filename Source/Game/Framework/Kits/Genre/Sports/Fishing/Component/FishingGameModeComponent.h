/**
 * @file FishingGameModeComponent.h
 * @brief 낚시 키트(`Game_Fishing`)의 디렉터 — 시간제 무게 대회 한 판(`FishingMatch`)을 진행합니다. 시간이 다했을 때 무게의 합이 가장 큰 사람이 이깁니다.
 * @details 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_Fishing` 의 `FishingViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          대회 데이터(`*.fishing.xml`)는 게임 기능 `Fishing` 이 범위에 걸고, 물고기 아이템은 씬 참조로 받는다(게임 범위의 아이템 카탈로그는 공통 것 하나다).
 *          시나리오: `dev/game/automation/fishing_match/`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingMatch.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FishingCatalog;
    class ItemCatalog;

    /**
     * @class FishingGameModeComponent
     * @brief 사람의 버튼과 상대의 규칙을 판에 넘기고, 끝난 판의 승패를 미니게임 결과로 냅니다.
     */
    REFLECT( Category = "Fishing", DisplayName = "Fishing Game Mode", Tooltip = "Runs one timed fishing contest: the player from one button, the rivals by rules; the heaviest total catch wins" )
    class SW_KIT_API FishingGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kLocalPlayer = 0; ///< 사람의 번호다

        explicit FishingGameModeComponent( GameObject& owner );
        ~FishingGameModeComponent() override;

        /** @brief 사람의 버튼이 지금 눌렸는지 적습니다. 입력을 받지 않는 때(`isAcceptingInput`)면 false 입니다. */
        [[nodiscard]] bool submitPlayerInput( bool bHeld );

        bool isAcceptingInput() const override { return isAwaitingPlayerCommand(); }
        /** @brief 이 판입니다. 열리지 않은 판이면 참가자가 없습니다. */
        const FishingMatch& getMatch() const { return _match; }
        /** @brief 이 판의 대회 데이터입니다. 열기 전이면 nullptr 입니다. */
        const FishingCatalog* findCatalog() const { return _pCatalog.get(); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 판의 알림을 소리와 로그로 냅니다. */
        void reportEvents();

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Item Data", Tooltip = "Item catalog with the fish of the contest (Fish and FishFight fragments)" )
        AssetRef<ItemCatalog> _itemDataPath{};
        PROPERTY( Required, Category = "Sound", DisplayName = "FishingEventType Sounds", Tooltip = "Sound event per FishingEventType of the local player; an empty value is silent (every key must be written)" )
        EnumArray<FishingEventType, hashed_string> _arrEventSound;

        BoundAssetRef<FishingCatalog> _pCatalog;
        BoundAssetRef<ItemCatalog>    _pItemCatalog;
        PROPERTY( CustomSave )
        FishingMatch _match; ///< 같은 카탈로그로 연 뒤에 읽는다(valueInitialized)
        PROPERTY( NoSave )
        vector<FishingEvent> _listEvent; ///< 갱신마다 비워 다시 쓰는 알림 그릇
    };
} // namespace sw
