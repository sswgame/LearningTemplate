/**
 * @file ExtractionRaidGameModeComponent.h
 * @brief 출격 · 탈출 키트(`Game_ExtractionRaid`)의 디렉터 — 기지에서 짐을 꾸려 나서고(`ExtractionRaidRun`) 탈출 · 쓰러짐 · 시간 초과로 판을 끝냅니다.
 * @details 탈출하면 `Win`, 쓰러지거나 시간이 다하면 `Lose` 다. 판 안에서는 저장하지 않는다(미니게임 정의의 `saveAllowed="false"`).
 *          계정(보관함 · 돈 · 의뢰)만 진행 파일(씬 칸 `_progressFile` — 없으면 판을 열지 않는다)로 남기고, 쓰는 때는 둘뿐이다: 기지를 나선 걸음(가방이 보관함을 떠났다)과 정산이 끝난 걸음.
 *          그래서 출격 중에 꺼진 판은 가방을 잃고, 기지에서 거래만 하고 나간 판은 계정이 통째로 그대로다(판 물건만 남거나 돈만 느는 일이 없다).
 *          거점 창구(팔기 · 사기 · 만들기 · 의뢰)는 씬이 가게 · 제작법 · 의뢰를 줄 때만 열린다. 읽지 못한 파일은 덮어쓰지 않는다.
 *          입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_ExtractionRaid` 의 `ExtractionRaidViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          자동 플레이(`isAutoPlayOn`)가 켜지면 플레이어 입력 대신 `ExtractionRaidRun::makeBotCommand` 의 명령으로 돈다.
 *          시나리오: `dev/game/automation/scrap_run/`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidRun.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ExtractionRaidCatalog;
    class ItemCatalog;
    class QuestCatalog;
    class RecipeCatalog;
    class ShopCatalog;

    /**
     * @class ExtractionRaidGameModeComponent
     * @brief 기지 → 출격 → 정산을 진행하고 계정 파일을 출격의 시작과 끝에만 씁니다.
     */
    REFLECT( Category = "ExtractionRaid", DisplayName = "Extraction Raid Game Mode", Tooltip = "Top-down extraction raid: pack a bag from the stash, leave the base, loot and fight bots, and keep the bag only by extracting" )
    class SW_KIT_API ExtractionRaidGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit ExtractionRaidGameModeComponent( GameObject& owner );
        ~ExtractionRaidGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 이번 걸음의 명령입니다. 누름은 다음 갱신 한 번에만 씁니다. */
        void setCommand( const ExtractionRaidCommand& command ) { _command = command; }

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        bool isAcceptingInput() const override { return isAwaitingPlayerCommand(); }
        /** @brief 열린 판의 규칙 상태입니다. 열린 판에서만 부른다(클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다. */
        const ExtractionRaidRun&     getRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        const ExtractionRaidCatalog* findCatalog() const { return _pCatalog.get(); }

        FUNCTION( Watch = "ExtractionRaid.Phase", Tooltip = "ExtractionRaidPhase name: Base, Raid or Settled" )
        optional<ExtractionRaidPhase> findPhase() const { return _run.transform( &ExtractionRaidRun::getPhase ); }
        FUNCTION( Watch = "ExtractionRaid.Result", Tooltip = "ExtractionRaidResult name: why the raid ended" )
        optional<ExtractionRaidResult> findResult() const { return _run.transform( &ExtractionRaidRun::getResult ); }
        FUNCTION( Watch = "ExtractionRaid.PlayerHealth", Tooltip = "Player health" )
        optional<float32> findPlayerHealth() const;
        FUNCTION( Watch = "ExtractionRaid.PlayerX", Tooltip = "Player position x" )
        optional<float32> findPlayerX() const;
        FUNCTION( Watch = "ExtractionRaid.PlayerZ", Tooltip = "Player position z" )
        optional<float32> findPlayerZ() const;
        FUNCTION( Watch = "ExtractionRaid.BleedCount", Tooltip = "Bleed stacks on the player" )
        optional<int32> findBleedCount() const;
        FUNCTION( Watch = "ExtractionRaid.ArmorTier", Tooltip = "Tier of the armor worn in the equipment slot (0: none)" )
        optional<int32> findArmorTier() const { return _run.transform( &ExtractionRaidRun::computeArmorTier ); }
        FUNCTION( Watch = "ExtractionRaid.BagItems", Tooltip = "Items carried in the raid bag" )
        optional<int32> findBagItemCount() const;
        FUNCTION( Watch = "ExtractionRaid.StashItems", Tooltip = "Items kept in the stash" )
        optional<int32> findStashItemCount() const;
        FUNCTION( Watch = "ExtractionRaid.VisibleBots", Tooltip = "Living bots inside the player's vision cone or near radius" )
        optional<int32> findVisibleBotCount() const { return _run.transform( &ExtractionRaidRun::countVisibleBots ); }
        FUNCTION( Watch = "ExtractionRaid.LivingBots", Tooltip = "Bots still standing" )
        optional<int32> findLivingBotCount() const { return _run.transform( &ExtractionRaidRun::countLivingBots ); }
        FUNCTION( Watch = "ExtractionRaid.Shots", Tooltip = "Rounds the player fired in this raid" )
        optional<int32> findShotCount() const { return _run.transform( &ExtractionRaidRun::getShotCount ); }
        FUNCTION( Watch = "ExtractionRaid.BlockedShots", Tooltip = "Player rounds stopped by a bot's armor in this raid" )
        optional<int32> findBlockedShotCount() const { return _run.transform( &ExtractionRaidRun::getBlockedCount ); }
        FUNCTION( Watch = "ExtractionRaid.RaidTimeLeft", Tooltip = "Seconds left to extract (0 in the base)" )
        optional<float32> findRaidTimeLeft() const { return _run.transform( &ExtractionRaidRun::getRaidTimeLeft ); }
        FUNCTION( Watch = "ExtractionRaid.KeptItems", Tooltip = "Items the settlement moved into the stash" )
        optional<int32> findKeptItemCount() const;
        FUNCTION( Watch = "ExtractionRaid.LostItems", Tooltip = "Items the settlement lost" )
        optional<int32> findLostItemCount() const;
        FUNCTION( Watch = "ExtractionRaid.Cursor", Tooltip = "Selected stash slot, or slot count + counter offer number" )
        optional<int32> findCursor() const { return _run.transform( &ExtractionRaidRun::getCursor ); }
        FUNCTION( Watch = "ExtractionRaid.Money", Tooltip = "Balance in the counter shop's currency" )
        optional<int64> findMoney() const { return _run.transform( &ExtractionRaidRun::computeMoney ); }
        FUNCTION( Watch = "ExtractionRaid.QuestsDone", Tooltip = "Counter orders completed" )
        optional<int32> findCompletedQuestCount() const { return _run.transform( &ExtractionRaidRun::countCompletedQuests ); }
        FUNCTION( Watch = "ExtractionRaid.WeaponTier", Tooltip = "Tier of the gun worn in the equipment slot (0: the starting gun)" )
        optional<int32> findWeaponTier() const { return _run.transform( &ExtractionRaidRun::computeWeaponTier ); }

        // 시나리오 · 확인용 — 자리 잡기와 긴 싸움을 건너뛴다. 판정은 평소 규칙 그대로다.
        FUNCTION( DevCommand = "extractionraid.place", Tooltip = "Put the player at x, z" )
        void placePlayer( float32 x, float32 z );
        FUNCTION( DevCommand = "extractionraid.face", Tooltip = "Turn the player toward the direction x, z" )
        void facePlayer( float32 x, float32 z );
        FUNCTION( DevCommand = "extractionraid.hurt", Tooltip = "Deal this much damage to the player" )
        void hurtPlayer( int32 damage );
        FUNCTION( DevCommand = "extractionraid.clock", Tooltip = "Set the seconds left to extract" )
        void setRaidClock( int32 remainingSeconds );
        FUNCTION( DevCommand = "extractionraid.reset_stash", Tooltip = "Empty the stash, the bag, the money and the orders, hand out the supplies again and write the stash file" )
        void resetStash();

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        ExtractionRaidRun& requireRun() { return _run.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 빈 계정으로 새 판을 만듭니다(상태 복원 · 보관함 초기화). 만들지 못하면 빈 값입니다. */
        [[nodiscard]] optional<ExtractionRaidRun> makeEmptyRun() const;
        /** @brief 받아 둔 카탈로그로 빈 계정의 보관함을 만듭니다. */
        ExtractionRaidStash makeStash() const;
        /** @brief 받아 둔 창구 카탈로그입니다(씬이 주지 않은 칸은 널). */
        ExtractionRaidCounter makeCounter() const { return ExtractionRaidCounter{ _pShopCatalog.get(), _pRecipeCatalog.get(), _pQuestCatalog.get() }; }

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Item Data", Tooltip = "Item catalog of the stash and the bag: names, stack sizes and values" )
        AssetRef<ItemCatalog> _itemDataPath{};
        PROPERTY( Category = "Data", DisplayName = "Shop Data", Tooltip = "Base counter shop (<Rules shop>). Empty: nothing to sell to or buy from" )
        AssetRef<ShopCatalog> _shopDataPath{};
        PROPERTY( Category = "Data", DisplayName = "Recipe Data", Tooltip = "What the base counter can make. Empty: nothing" )
        AssetRef<RecipeCatalog> _recipeDataPath{};
        PROPERTY( Category = "Data", DisplayName = "Quest Data", Tooltip = "Orders handed out at the base counter. Empty: none. Needs a shop for the reward currency" )
        AssetRef<QuestCatalog> _questDataPath{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Fire Sound" )
        hashed_string _fireSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Loot Sound" )
        hashed_string _lootSound{};

        BoundAssetRef<ExtractionRaidCatalog> _pCatalog;
        BoundAssetRef<ItemCatalog>           _pItemCatalog; ///< 보관함 · 가방이 빌린다
        BoundAssetRef<ShopCatalog>           _pShopCatalog;
        BoundAssetRef<RecipeCatalog>         _pRecipeCatalog;
        BoundAssetRef<QuestCatalog>          _pQuestCatalog;
        PROPERTY( CustomState )
        optional<ExtractionRaidRun> _run; ///< 비어 있으면 열리지 않은 판이다
        PROPERTY( Transient )
        ExtractionRaidCommand _command;
    };
} // namespace sw
