/**
 * @file CreatureTownGameModeComponent.h
 * @brief 생물 생활 키트(`Game_CreatureLife`)의 디렉터 — 플레이어의 부탁 일지 · 생물 호감도를 열고, 마을(`CreatureTown`)을 공유 시계 · 지갑 위에 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트 — 마을 · 카탈로그)을 들고 씬과 잇는다. 마을 오브젝트 · 생물의 모습과 대화 입력은 클라이언트 모듈(`Game_Client_CreatureLife` 의
 *          `CreatureTownViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          월드 상태(시계 · 날씨 · 땅)는 같은 오브젝트의 앞 디렉터가 연다(혼자 쓰는 씬은 `GameStateComponent::_bOpenAtBeginPlay`) — 열리지 않았으면 여기서 다른 설정으로 열지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureLifeCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureTown.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameStateComponent;
    class QuestLog;
    class QuestLogComponent;
    class ReputationComponent;
    class Wallet;

    /** @struct CreatureTownPlacement @brief 마을 셀 하나에 놓을 오브젝트입니다(디렉터의 씬 데이터 — 시작 배치 · 마을 업그레이드). */
    REFLECT()
    struct CreatureTownPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Town object (the object of a habitat key in the creature catalog)" )
        CatalogKey<HabitatCell> _object{};
        PROPERTY( Min = 0 )
        int32 _x{ 0 };
        PROPERTY( Min = 0 )
        int32 _y{ 0 };
    };

    /**
     * @class CreatureTownGameModeComponent
     * @brief 마을 한 판입니다. 같은 오브젝트에서 월드 상태를 여는 디렉터 뒤에 붙어 그 디렉터가 이번 틱에 번 돈을 봅니다.
     * @details 시가 넘어가면 방문을 굴리고, 날이 넘어가면 하루를 넘긴다. 마을에 사는 생물은 카탈로그에 적힌 부탁(`<Species requests>`)을 받을 수 있게 되는 대로 한다.
     *          플레이어 지갑이 `_upgradePrice` 를 낼 수 있고 `_upgradeHabitat` 서식지가 아직 없으면 마을 업그레이드(`_listUpgradeObject`)을 산다.
     *          상태는 마을 하나(구간 'CTWN')이고 부탁 일지 · 호감도(공유 평판의 세력 `creature.<종>`) · 지갑은 플레이어 상태에 있다. 시작 배치는 공유 일지에 서식지 수를 알리므로
     *          새 판일 때만 놓는다.
     */
    REFLECT( Category = "CreatureLife", DisplayName = "Creature Town Game Mode", Tooltip = "Runs the creature town kit on the shared game state behind the game mode that opens it" )
    class SW_KIT_API CreatureTownGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr FormatDesc kStateFormat{ "MVTN" };

        CreatureTownGameModeComponent();
        ~CreatureTownGameModeComponent() override;

        // ---- 명령(판이 열린 동안만 받는다, 게임 스레드) ----
        /** @brief 생물과 대화합니다(하루 한 번 — 마을이 막는다). 판이 열리기 전이거나 마을이 거절하면 false 입니다. */
        [[nodiscard]] bool submitTalk( const hashed_string& speciesID );
        /** @brief 플레이어 가방의 아이템 하나를 생물에게 선물합니다(하루 한 번 — 마을이 막는다). 판이 열리기 전이거나 마을이 거절하면 false 입니다. */
        [[nodiscard]] bool submitGift( const hashed_string& speciesID, const hashed_string& itemID );
        /** @brief 플레이어 가방의 @p itemID 를 받은 부탁의 `Deliver` 목표에 건넵니다. 하나도 건네지 못하면 false 입니다. */
        [[nodiscard]] bool submitDeliver( const hashed_string& itemID );
        /** @brief 생물의 능력을 셀 (@p x, @p y) 에 씁니다. 산출물은 플레이어 가방으로 갑니다. 마을이 거절하면 false 입니다. */
        [[nodiscard]] bool submitUseAbility( const hashed_string& speciesID, const hashed_string& abilityID, int32 x, int32 y );
        /** @brief 빈 셀 (@p x, @p y) 에 집을 짓고 집 없는 생물을 들입니다. 셀이 막혔으면 false 입니다. */
        [[nodiscard]] bool submitBuildHouse( int32 x, int32 y, int32 capacity );

        // ---- 읽기(클라이언트 모듈) ----
        /** @brief 열린 판의 마을입니다. 열리지 않았으면 멈춥니다(`requireTown`, 클라이언트 뷰는 열린 판에서만 돈다). */
        const CreatureTown& getTown() const { return requireTown(); }
        /** @brief 지금 카탈로그입니다(다시 읽힌 판을 따라간다). 판이 열리기 전이면 nullptr 일 수 있습니다. */
        const CreatureLifeCatalog* getCatalog() const { return _pCatalog.get(); }
        /** @brief `getCatalog` 를 소유 포인터로 돌려줍니다 — 어느 판과 견주었는지 기억하는 뷰가 쥔다. */
        shared_ptr<const CreatureLifeCatalog> getCatalogSnapshot() const { return _pCatalog.snapshot(); }
        /** @brief 마을 모습(오브젝트 · 사는 생물)의 판입니다 — 바꾸거나 복원할 때마다 오르고, 열린 판은 1 이상입니다. 뷰는 이 값이 바뀐 때만 맞춘다. */
        uint32 getTownRevision() const { return _townRevision; }
        /** @brief 지은 집 수입니다. 판이 열리기 전이면 값이 없습니다. */
        FUNCTION( Watch = "CreatureTown.HouseCount", Tooltip = "Houses built in the creature town" )
        optional<int32> findHouseCount() const { return _town.has_value() ? optional<int32>( static_cast<int32>( _town->getHouses().size() ) ) : nullopt; }
        /** @brief 마을 매력도 단계 번호입니다(단계가 없으면 -1). 판이 열리기 전이면 값이 없습니다. */
        FUNCTION( Watch = "CreatureTown.AppealTier", Tooltip = "Appeal tier index of the creature town (-1: no tier reached)" )
        optional<int32> findAppealTierIndex() const { return _town.has_value() ? optional<int32>( _town->getAppealTierIndex() ) : nullopt; }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        const CreatureTown& requireTown() const { return _town.value( SW_FUNCTION_SIGNATURE ); }
        CreatureTown&       requireTown() { return _town.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 마을을 만들고 공유 상태(일지 · 평판 · 시계)를 빌립니다(시작과 복원이 같은 설정으로 만든다). 크기가 범위 밖이면 마을이 오류를 남기고 nullopt 입니다. */
        [[nodiscard]] optional<CreatureTown> makeTown( GameStateComponent& state, ReputationComponent& reputation, QuestLogComponent& questLog ) const;
        /** @brief 같은 판의 공유 땅이 있으면 마을 셀을 `_landCell` 에서 차지합니다(마을 · 밭 · 집 부지가 같은 땅을 나눈다). 땅이 없으면 단독이라 true, 다른 키트가 쥔 칸과 겹치면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool claimTownLand( GameStateComponent& state, CreatureTown& town ) const;
        /** @brief 배치 목록을 셀에 놓습니다. 놓지 못한 줄마다 오류를 남기고 false 입니다(데이터 오류). */
        [[nodiscard]] bool placeObjects( const vector<CreatureTownPlacement>& listPlacement );
        /** @brief 마을에 사는 생물이 카탈로그의 부탁 가운데 아직 받지 않은 것을 합니다. */
        void startOfferedRequests( const QuestLog& questLog );
        /** @brief 지갑이 낼 수 있고 업그레이드 서식지가 없으면 마을 업그레이드를 삽니다. 셀이 모두 오브젝트를 받고 하나라도 바뀔 때만 치릅니다. */
        void buyUpgrade( Wallet& wallet, int32 day );
        /** @brief 마을이 낸 알림(서식지 · 방문 · 호감도 · 부탁 · 능력 · 매력)을 소리와 로그로 알립니다. */
        void reportTownEvents( int32 day );

    private:
        PROPERTY( Category = "Data", DisplayName = "Creature Data", Tooltip = "Creature life catalog XML" )
        AssetRef<CreatureLifeCatalog> _creatureDataPath;
        PROPERTY( Category = "Data", DisplayName = "Quest Data", Tooltip = "Quest catalog XML of the creature requests" )
        AssetRef<QuestCatalog> _questDataPath;
        PROPERTY( Category = "Data", DisplayName = "Friendship Data", Tooltip = "Reputation catalog XML, one faction (creature.<species>) per creature" )
        AssetRef<ReputationCatalog> _friendshipDataPath;
        PROPERTY( Category = "World", DisplayName = "Town Size", Tooltip = "Cells on one side of the square town (1 cell = 1 m); required", Min = 1 )
        int32 _townSize{ 0 };
        PROPERTY( Category = "World", DisplayName = "Land Cell", Tooltip = "Cell of the shared land where the town's first cell stands; unused when the shared state has no land" )
        int2 _landCell{};
        PROPERTY( Category = "Player", DisplayName = "Bag Slots", Tooltip = "Slots of the player bag the gifts, deliveries and ability yields use; required", Min = 1 )
        int32 _bagSlotCount{ 0 };
        PROPERTY( Category = "World", DisplayName = "Weather Without Catalog", Tooltip = "Weather id the visits are rolled with when the shared state runs no weather catalog" )
        hashed_string _fixedWeatherID{};
        PROPERTY( Category = "Layout", DisplayName = "Start Objects", Tooltip = "Objects a fresh town starts with" )
        vector<CreatureTownPlacement> _listStartObject{};
        PROPERTY( Category = "Economy", DisplayName = "Upgrade Habitat", Tooltip = "Habitat the town buys once the player can pay for it (empty: no upgrade)" )
        CatalogKey<HabitatDef> _upgradeHabitat{};
        PROPERTY( Category = "Economy", DisplayName = "Upgrade Price", Tooltip = "Price of the upgrade in the default currency of the player wallet", Min = 0 )
        int32 _upgradePrice{ 0 };
        PROPERTY( Category = "Economy", DisplayName = "Upgrade Objects", Tooltip = "Objects that form the upgrade habitat" )
        vector<CreatureTownPlacement> _listUpgradeObject{};
        PROPERTY( Required, Category = "Sound", DisplayName = "CreatureTownEventKind Sounds", Tooltip = "Sound event per CreatureTownEventKind; an empty value is silent (every key must be written)" )
        EnumArray<CreatureTownEventKind, hashed_string> _arrEventSound;

        BoundAssetRef<ItemCatalog>          _pItemCatalog;       ///< 플레이어 가방이 묶는 게임의 아이템 카탈로그(허브 데이터 `items`)
        BoundAssetRef<CreatureLifeCatalog>  _pCatalog;           ///< 마을이 빌린다 — 다시 읽히면 베이스가 상태를 왕복시켜 새 판에 다시 묶는다(`acquireRequired`)
        shared_ptr<const QuestCatalog>      _pQuestCatalog;      ///< 처음 연 때의 판 — 부탁 일지가 빌린다(일지는 첫 카탈로그만 쓴다)
        shared_ptr<const ReputationCatalog> _pFriendshipCatalog; ///< 처음 연 때의 판 — 평판이 빌린다(평판은 첫 카탈로그만 쓴다)
        PROPERTY( CustomState )
        optional<CreatureTown> _town; ///< 열린 판이면 값이 있다. 읽을 때는 같은 카탈로그 · 크기로 `makeTown` 한 새 마을에 읽어 성공하면 바꾼다
        PROPERTY( Transient )
        vector<CreatureTownEvent> _listTownEvent; ///< `reportTownEvents` 의 임시 목록(용량만 넘긴다)
        PROPERTY( Transient )
        uint32 _townRevision; ///< `getTownRevision`. 뷰가 맞출 때를 알리는 판이라 싣지 않고 읽을 때마다 오른다
    };
} // namespace sw
