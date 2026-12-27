/**
 * @file ScavengerGameModeComponent.h
 * @brief 협동 수집 공포 키트(`Game_CoopScavenger`)의 디렉터 — 할당량 한 주기(또는 여러 주기)의 원정을 진행합니다. 규칙은 키트의 원정(`ScavengerExpedition`)이고, 디렉터는 승무원의 걸음 ·
 *        위협의 움직임 · 우주선 레버 · 터미널 구매를 씬 데이터의 시간으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트)을 들고 씬과 잇는다. 입력 읽기 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_CoopScavenger`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          걸음은 이어진 곳(방 · 바깥 · 우주선) 한 칸이고, 든 무게가 걸음 시간을 늘린다. 승무원 0 은 늘 사람이고, 나머지는 그 승무원의 입력이 처음 온 때부터 사람이 잡는다(그 전에는 봇).
 *          한 판의 지갑 · 깃발 · 우주선 창고는 디렉터가 가지며 바탕 판에는 번 돈만 결과로 나간다. 자리는 모두 절대 자리다.
 *          시계 · 날씨는 같은 오브젝트의 월드 상태(`GameStateComponent`, 맨 앞)의 것이다 — 하루 길이는 카탈로그를 따르고 내려 있는 동안만 흐르며, 날씨는 해 · 하늘(`<SceneBinding>`)과 고철 값 · 위협에 걸린다.
 *          터미널에서 산 물건은 우주선 창고에 들어 판이 끝날 때까지 승무원 모두가 쓴다: 자물쇠 따개(`_unlockItem`)는 잠긴 문을 열게 하고, 장화(`_speedItem`)는 걸음을 줄이고,
 *          무전기(`_radioItem`)는 말을 어디서든 들리게 한다(음성은 `ScavengerNetSessionComponent`). 서버의 판을 받는 클라이언트의 디렉터는 판을 돌리지 않는다.
 *          시나리오: `dev/game/automation/coop_scavenger/coop_scavenger_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerExpedition.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerThreat.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;

    /** @brief 승무원 하나가 한 걸음에 내는 명령입니다. 사람의 입력과 봇이 같은 모양을 쓴다. 디렉터의 상태 칸(받아 둔 입력) 원소로 실린다. */
    REFLECT()
    struct SW_KIT_API ScavengerCommand
    {
        REFLECT_BODY();
        PROPERTY()
        hashed_string _moveTo{}; ///< 걸어갈 이웃(비면 서 있는다)
        PROPERTY()
        hashed_string _buyItemID{}; ///< 궤도의 터미널에서 하나 살 아이템(비면 사지 않는다)
        PROPERTY()
        hashed_string _toggleDoorID{}; ///< 우주선에서 원격으로 여닫을 보안 문의 방(비면 조작하지 않는다)
        PROPERTY()
        hashed_string _routeMoonID{}; ///< 궤도의 터미널에서 갈 위성(비면 그대로다)
        PROPERTY()
        float2 _face{}; ///< 볼 방향(0 이면 걸은 쪽을 본다)
        PROPERTY()
        uint8 _bUseTriggered : 1; ///< 줍기 · 싣기 · 팔기 · 잠긴 문 열기
        PROPERTY()
        uint8 _bLeverTriggered : 1; ///< 착륙 · 이륙
        PROPERTY()
        uint8 _bLightTriggered : 1; ///< 손전등 켜고 끄기
        PROPERTY()
        uint8 _bHitTriggered : 1; ///< 삽 휘두르기
        PROPERTY()
        uint8                  _bTalkTriggered : 1; ///< 근접 음성 · 무전 한 마디
        [[maybe_unused]] uint8 _reserved       : 3;

        ScavengerCommand()
            : _bUseTriggered{ SW_FALSE }
            , _bLeverTriggered{ SW_FALSE }
            , _bLightTriggered{ SW_FALSE }
            , _bHitTriggered{ SW_FALSE }
            , _bTalkTriggered{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        bool isIdle() const
        {
            const bool bNoTarget = _moveTo.empty() && _buyItemID.empty() && _toggleDoorID.empty() && _routeMoonID.empty() && _face._x == 0.0f && _face._y == 0.0f;
            const bool bNoPress  = _bUseTriggered == SW_FALSE && _bLeverTriggered == SW_FALSE && _bLightTriggered == SW_FALSE;
            return bNoTarget && bNoPress && _bHitTriggered == SW_FALSE && _bTalkTriggered == SW_FALSE;
        }
    };

    /**
     * @class ScavengerGameModeComponent
     * @brief 궤도 → 착륙 → 고철 나르기 → 이륙 → 회사 매입 → 할당량 판정을 승무원 명령과 봇으로 진행합니다.
     */
    REFLECT( Category = "CoopScavenger", DisplayName = "Scavenger Game Mode",
             Tooltip = "Runs a coop scavenger expedition: crew from input commands or bots hauls scrap, threats roam, the company buys and the quota decides" )
    class SW_KIT_API ScavengerGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit ScavengerGameModeComponent( GameObject& owner );
        ~ScavengerGameModeComponent() override;

        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 승무원 @p player 의 이번 프레임 명령을 넘깁니다. 다음 걸음이 씁니다(걸어갈 곳은 마지막 값, 누름은 걸음이 쓸 때까지 모은다).
         * @details 빈 명령이 아니면 그 승무원을 사람이 잡은 것으로 본다.
         * @return 판이 진행 중이고 그 승무원이 있으면 true 입니다.
         */
        [[nodiscard]] bool submitCrewCommand( int32 player, const ScavengerCommand& command );
        /** @brief 승무원 @p player 가 받아 둔 명령을 꺼내고 비웁니다(클라이언트가 서버로 보낸다). 없는 승무원이면 빈 명령입니다. */
        ScavengerCommand takeCrewCommand( int32 player );
        /** @brief 승무원 @p player 를 잡던 로컬 사용자가 떠났습니다(패드가 끊겼다). 받아 둔 명령을 버리고 봇이 이어받습니다. 승무원 0 과 접속한 사람이 잡은 승무원은 그대로다. */
        void releaseCrew( int32 player );
        /** @brief 접속한 사람이 잡은 승무원의 비트입니다. 빠진 자리는 다시 봇이 잡습니다. */
        void setRemoteSeats( uint32 mask );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 원정입니다. 판을 열기 전에 부르면 오류로 멈춥니다. */
        const ScavengerExpedition&     getExpedition() const { return requireExpedition(); }
        const vector<ScavengerThreat>& getThreats() const { return _listThreat; }
        /** @brief 판이 열렸고 결과가 나지 않았으면 true 입니다. */
        bool isAcceptingInput() const override { return isMatchInProgress(); }
        bool isHuman( int32 player ) const;
        /** @brief 서버의 판을 받기만 하는 클라이언트면 true 입니다. */
        bool isReplica() const;
        /** @brief 이 화면의 첫 사용자가 잡는 승무원입니다. 클라이언트가 자리를 모르면 음수입니다. */
        int32 getLocalCrew() const;
        /** @brief 승무원 @p from 의 곳에서 @p to 의 곳까지 걸음 수입니다(잠긴 문은 지나지 못한다). 길이 없거나 없는 승무원이면 `kNoPath` 입니다. */
        int32                  computeCrewSteps( int32 from, int32 to ) const;
        static constexpr int32 kNoPath = -1;
        FUNCTION( Watch = "Scavenger.CrewSteps", Tooltip = "Areas between crew member 0 and crew member 1; -1 without a path" )
        optional<int32> findCrewSteps() const;
        /** @brief 우주선에 무전기가 있으면 true 입니다. */
        FUNCTION( Watch = "Scavenger.HasRadio", Tooltip = "1 while the ship holds a walkie-talkie" )
        bool hasRadio() const { return _storage.has_value() && _storage->hasItem( _radioItem.key() ); }
        /** @brief 승무원 @p player 가 있는 곳에서 @p direction(x 오른쪽 · y 앞) 쪽의 이웃입니다. 그쪽에 이웃이 없으면 빈 이름입니다(잠긴 문의 이웃도 답한다). */
        hashed_string findNeighborToward( int32 player, const float2& direction ) const;
        /** @brief 곳 @p areaID 의 절대 자리입니다(지도 칸 × 간격). 지도에 없는 곳(착륙 전의 우주선)은 원점입니다. */
        AbsolutePosition computeAreaPosition( const hashed_string& areaID ) const;
        // 아래 읽기는 판을 연 뒤에만 부른다(열기 전이면 `requireExpedition` 이 멈춘다). 감시 값(`find…`)은 열기 전에 값이 없다.
        ScavengerPhase getPhase() const { return requireExpedition().getPhase(); }
        FUNCTION( Watch = "Scavenger.Phase", Tooltip = "ScavengerPhase name of the expedition" )
        optional<ScavengerPhase> findPhase() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getPhase ); }
        int32                    getQuota() const { return requireExpedition().getQuota().getQuota(); }
        FUNCTION( Watch = "Scavenger.Quota", Tooltip = "Quota of this cycle" )
        optional<int32> findQuota() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getQuota ); }
        int32           getFulfilled() const { return requireExpedition().getQuota().getFulfilled(); }
        FUNCTION( Watch = "Scavenger.Fulfilled", Tooltip = "Credits sold towards the quota" )
        optional<int32> findFulfilled() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getFulfilled ); }
        int32           getDaysLeft() const { return requireExpedition().getQuota().getDaysLeft(); }
        FUNCTION( Watch = "Scavenger.DaysLeft", Tooltip = "Days before the deadline day" )
        optional<int32> findDaysLeft() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getDaysLeft ); }
        int32           getShipValue() const { return requireExpedition().computeShipValue(); }
        FUNCTION( Watch = "Scavenger.ShipValue", Tooltip = "Value of the scrap on the ship" )
        optional<int32> findShipValue() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getShipValue ); }
        int32           getCredits() const { return static_cast<int32>( requireExpedition().getCredits() ); }
        FUNCTION( Watch = "Scavenger.Credits", Tooltip = "Credits of the crew" )
        optional<int32> findCredits() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getCredits ); }
        int32           getGroundScrapCount() const { return static_cast<int32>( requireExpedition().getFacility().getGroundScrap().size() ); }
        FUNCTION( Watch = "Scavenger.GroundScrap", Tooltip = "Scrap left on the moon" )
        optional<int32> findGroundScrapCount() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getGroundScrapCount ); }
        FUNCTION( Watch = "Scavenger.Threats", Tooltip = "Threats on the moon" )
        int32 getThreatCount() const { return static_cast<int32>( _listThreat.size() ); }
        /** @brief 승무원 0 이 우주선 안이면 true 입니다. */
        bool isPlayerInShip() const;
        FUNCTION( Watch = "Scavenger.PlayerInShip", Tooltip = "1 while crew member 0 is in the ship" )
        optional<bool> findPlayerInShip() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::isPlayerInShip ); }
        /** @brief 모든 승무원이 든 것의 수입니다. */
        int32 countCarried() const;
        FUNCTION( Watch = "Scavenger.Carried", Tooltip = "Scrap in the hands of the crew" )
        optional<int32> findCarried() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::countCarried ); }
        /** @brief 지금 위성에 내려 흐른 하루의 비율(0 도착, 1 자동 이륙)입니다. */
        float32 computeDayRatio() const;
        /** @brief 원격으로 여닫을 보안 문의 방입니다. 위협이 있는 보안 문의 방이 먼저이고, 아니면 첫 보안 문입니다. 없으면 빈 이름입니다. */
        hashed_string findRemoteDoor() const;
        int32         getOpenDoorCount() const { return requireExpedition().getFacility().getOpenDoorCount(); }
        FUNCTION( Watch = "Scavenger.OpenDoors", Tooltip = "Security doors that are open" )
        optional<int32> findOpenDoorCount() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getOpenDoorCount ); }
        /** @brief 승무원 0 의 손전등이 켜졌으면 true 입니다. */
        bool isPlayerLightOn() const;
        FUNCTION( Watch = "Scavenger.LightOn", Tooltip = "1 while crew member 0 has the flashlight on" )
        optional<bool> findPlayerLightOn() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::isPlayerLightOn ); }
        /** @brief 동료의 경고를 기억하는 산 승무원 수입니다. */
        int32 countWarned() const;
        FUNCTION( Watch = "Scavenger.Warned", Tooltip = "Living crew who remember a warning about a threat" )
        optional<int32> findWarned() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::countWarned ); }
        FUNCTION( Watch = "Scavenger.PlayerWarningSteps", Tooltip = "Areas between crew member 0 and the warned threat; no value without a warning" )
        optional<int32> findPlayerWarningSteps() const;
        FUNCTION( Watch = "Scavenger.Noise", Tooltip = "Sounds that threats can still hear" )
        int32 getNoiseCount() const { return static_cast<int32>( _listNoise.size() ); }
        /** @brief 우주선에 자물쇠 따개가 있으면 true 입니다(잠긴 문을 열 수 있다). */
        FUNCTION( Watch = "Scavenger.CanUnlock", Tooltip = "1 while the ship holds a lockpick" )
        bool canUnlockDoor() const { return _storage.has_value() && _storage->hasItem( _unlockItem.key() ); }
        /** @brief 이 판의 터미널 가게입니다. 가게 표에 없으면 nullptr 이고, 열기 전에 부르면 오류로 멈춥니다. */
        const ShopDef* findTerminal() const;
        /** @brief 아이템 카탈로그의 정의입니다(HUD 가 이름을 읽는다). 없으면 nullptr 이고, 열기 전에 부르면 오류로 멈춥니다. */
        const ItemDef* findItem( const hashed_string& itemID ) const { return requireBound( _pItemCatalog ).find( itemID ); }
        /** @brief 터미널에서 사는 값입니다. 팔지 않으면 0 입니다. */
        int32 computeTerminalPrice( const hashed_string& itemID ) const;
        /** @brief 카탈로그의 위성 모두입니다(터미널이 회사를 뺀 위성을 행선지로 보인다). */
        const vector<ScavengerMoonDef>& getMoons() const { return requireBound( _pCatalog ).getMoons(); }
        /** @brief 지금 궤도에서 @p moon 으로 가는 비용입니다. 이미 그 위성이면 0 입니다. */
        int32 computeRouteCost( const ScavengerMoonDef& moon ) const { return requireExpedition().getMoon() == &moon ? 0 : moon._routeCost; }
        /** @brief 월드 상태 시계의 시(0..23)입니다. 열기 전이면 0 입니다. */
        int32 getHour() const;
        /** @brief 지금 날씨의 값 @p valueName(`ScavengerExpedition::getScrapValueWeatherName` · `getThreatWeatherName`)의 배율(%)입니다. 날씨가 정하지 않으면 100 입니다. */
        int32 computeWeatherPercent( const hashed_string& valueName ) const;
        FUNCTION( Watch = "Scavenger.Weather", Tooltip = "Weather id of the current moon; empty before the first landing" )
        hashed_string getWeather() const;
        FUNCTION( Watch = "Scavenger.ScrapPercent", Tooltip = "Scrap value scale of the weather in percent" )
        int32   getScrapPercent() const { return computeWeatherPercent( ScavengerExpedition::getScrapValueWeatherName() ); }
        float32 getPlayerHealth() const;
        FUNCTION( Watch = "Scavenger.PlayerHealth", Tooltip = "Health of crew member 0" )
        optional<float32> findPlayerHealth() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getPlayerHealth ); }
        int32             getAliveCrew() const { return requireExpedition().countAlive(); }
        FUNCTION( Watch = "Scavenger.AliveCrew", Tooltip = "Living crew members" )
        optional<int32> findAliveCrew() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getAliveCrew ); }
        float32         getPlayerSpeedScale() const;
        FUNCTION( Watch = "Scavenger.PlayerSpeedScale", Tooltip = "Walk speed scale of crew member 0 under the carried weight" )
        optional<float32> findPlayerSpeedScale() const { return _expedition.transformWith( *this, &ScavengerGameModeComponent::getPlayerSpeedScale ); }
        FUNCTION( Watch = "Scavenger.Fine", Tooltip = "Credits paid for the dead at the last departure that had a fine" )
        int32 getFine() const { return _fine; }
        FUNCTION( Watch = "Scavenger.ThreatKills", Tooltip = "Threats the crew killed this match" )
        int32 getThreatKillCount() const { return _threatKillCount; }
        FUNCTION( Watch = "Scavenger.ThreatFrozen", Tooltip = "1 while the first threat of the kind (key) stands still because someone watches it; no value without such a threat" )
        optional<bool> findThreatFrozen( const hashed_string& typeID ) const;

        // ---- 개발 명령 ----
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.goto", Tooltip = "Put a crew member in an area of the moon (ship, outside, entrance, room1 ...), past locked doors" ) bool placeCrew( int32 player, const hashed_string& areaID );
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.spawnthreat", Tooltip = "Put a threat of the catalog in an area of the moon" ) bool spawnThreat( const hashed_string& typeID, const hashed_string& areaID );
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.hurt", Tooltip = "Take health from a crew member" ) bool hurtCrew( int32 player, float32 damage );
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.skiptohour", Tooltip = "Move the day on the moon forward to an hour before the automatic departure" ) bool skipToHour( float32 hour );

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 씬 데이터가 가리키는 위성 · 가게 · 아이템이 카탈로그에 있는지 봅니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateKeys() const;
        /** @brief 지갑 · 깃발 · 창고를 비우고 월드 상태의 시계 · 날씨로 원정을 새로 엽니다(판을 열 때 · 상태를 읽기 전). 원정이 거절하면 이유를 남기고 false 입니다. */
        [[nodiscard]] bool         initializeExpedition();
        const ScavengerExpedition& requireExpedition() const { return _expedition.value( SW_FUNCTION_SIGNATURE ); }
        ScavengerExpedition&       requireExpedition() { return _expedition.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief `startGame` 이 묶은 카탈로그입니다. 열기 전에 부르면 오류로 멈춥니다. */
        template <typename TCatalog>
        static const TCatalog& requireBound( const BoundAssetRef<TCatalog>& bound )
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( bound.get(), SW_FUNCTION_SIGNATURE );
        }
        /** @brief 내려 있는 동안만 월드 상태의 시계(와 날씨)를 흘립니다. */
        void updateClock();
        /** @brief 승무원 하나의 명령을 적용합니다. */
        void applyCommand( int32 player, const ScavengerCommand& command, GameSeconds frameTime );
        /** @brief 쓰기 — 회사의 우주선 안이면 팔고, 우주선 안이면 싣고, 바닥 고철이 있으면 줍고, 아니면 자물쇠 따개로 곁의 잠긴 문을 엽니다. */
        void use( int32 player );
        /** @brief 레버 — 궤도면 (마감 날이면 회사로 잡고) 내리고, 우주선 안이면 이륙합니다. */
        void pullLever( int32 player );
        /** @brief 삽이 있으면 곁의 괴물을 치고, 친 괴물이 있으면 true 입니다. 죽은 괴물은 감독에 알립니다. */
        [[nodiscard]] bool hit( int32 player );
        /** @brief 말 한 마디 — 말한 이가 보는 위협을 들리는 동료에게 알립니다. 우주선의 사람은 모든 위협을 봅니다(지도 · 카메라 안내). */
        void talk( int32 player );
        /** @brief @p areaID 에서 @p reach 칸까지 들리는 소리를 냅니다. */
        void emitNoise( const hashed_string& areaID, int32 reach );
        /** @brief 사람이 없는 승무원의 명령입니다. */
        ScavengerCommand makeBotCommand( int32 player ) const;
        void             updateThreats( float32 deltaTime );
        /** @brief 위협 하나를 @p areaID 에 세웁니다. @p typeID 는 카탈로그에 있어야 합니다. @p spawnID 는 감독이 낸 번호(감독 밖에서 세웠으면 0)입니다. */
        void addThreat( const hashed_string& typeID, const hashed_string& areaID, uint32 spawnID, bool bIndoor );
        /** @brief 이벤트를 위협 · 로그 · 결과로 옮깁니다. */
        void settle();

    private:
        PROPERTY( Category = "Expedition", DisplayName = "Company Moon", Tooltip = "Moon id (catalog) the ship goes to on the deadline day" )
        CatalogKey<ScavengerMoonDef> _companyMoon{};
        PROPERTY( Required, Category = "Expedition", DisplayName = "Threat Table", Tooltip = "Budget and entries of the threats; tag entries Indoor or Outdoor" )
        AssetRef<SpawnTable> _threatTable;
        PROPERTY( Required, Category = "Expedition", DisplayName = "Weather", Tooltip = "Weather catalog of the moons: season names are moon ids, values scrapValue and threat scale the scrap and the threats" )
        AssetRef<WeatherCatalog> _weatherCatalog;
        PROPERTY( Required, Category = "Terminal", DisplayName = "Terminal Shops", Tooltip = "Shop catalog that holds the terminal shop of the scavenger catalog" )
        AssetRef<ShopCatalog> _shopCatalog;
        PROPERTY( Category = "Terminal", DisplayName = "Unlock Item", Tooltip = "Item that lets the crew open locked doors while it is on the ship" )
        CatalogKey<ItemDef> _unlockItem{};
        PROPERTY( Category = "Terminal", DisplayName = "Speed Item", Tooltip = "Item that shortens every step of the crew while it is on the ship" )
        CatalogKey<ItemDef> _speedItem{};
        PROPERTY( Category = "Terminal", DisplayName = "Speed Item Step Scale", Tooltip = "Step time scale with the speed item on the ship", Min = 0.01, Max = 1.0 )
        float32 _speedItemStepScale{ 1.0f };
        PROPERTY( Category = "Terminal", DisplayName = "Flashlight Item", Tooltip = "Item that lets the crew switch a light on while it is on the ship" )
        CatalogKey<ItemDef> _lightItem{};
        PROPERTY( Category = "Terminal", DisplayName = "Weapon Item", Tooltip = "Item that lets the crew hit threats while it is on the ship" )
        CatalogKey<ItemDef> _weaponItem{};
        PROPERTY( Category = "Terminal", DisplayName = "Radio Item", Tooltip = "Item that carries talk to every crew member, however far" )
        CatalogKey<ItemDef> _radioItem{};
        PROPERTY( Category = "Expedition", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 11 };
        PROPERTY( Category = "Expedition", DisplayName = "Crew", Min = 1, Max = 8 )
        int32 _crewCount{ 2 };
        PROPERTY( Category = "Expedition", DisplayName = "Cycles To Win", Min = 1 )
        int32 _cyclesToWin{ 1 };
        PROPERTY( Category = "Expedition", DisplayName = "Ship Storage Slots", Min = 1 )
        int32 _storageSlotCount{ 8 };
        PROPERTY( Category = "Crew", DisplayName = "Step Time", Tooltip = "Time one area takes to cross with empty hands", Min = 0.01, Units = s )
        Duration _step{ Duration::fromSeconds( 0.6 ) };
        PROPERTY( Category = "Crew", DisplayName = "Area Spacing", Tooltip = "Distance between neighbouring areas of the layout", Min = 0.1, Units = m )
        float32 _areaSpacing{ 6.0f };
        PROPERTY( Category = "Threat", DisplayName = "Threat Life Time", Min = 0.01, Units = s )
        Duration _threatLife{ Duration::fromSeconds( 60 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "ScavengerEventType Sounds", Tooltip = "Sound event per ScavengerEventType; an empty value is silent (every key must be written)" )
        EnumArray<ScavengerEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Pickup Sound" )
        hashed_string _pickupSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Loaded Sound" )
        hashed_string _loadedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Unlocked Sound" )
        hashed_string _unlockedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Bought Sound" )
        hashed_string _boughtSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Talk Sound", Tooltip = "Line without a walkie-talkie" )
        hashed_string _talkSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Radio Sound", Tooltip = "Line carried by the walkie-talkie" )
        hashed_string _radioSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Light Sound" )
        hashed_string _lightSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Kill Sound" )
        hashed_string _killSound;

        BoundAssetRef<ScavengerCatalog>  _pCatalog;
        BoundAssetRef<SpawnTable>        _pThreatTable;
        BoundAssetRef<ShopCatalog>       _pShopCatalog;
        BoundAssetRef<ItemCatalog>       _pItemCatalog;    ///< 게임 범위의 아이템 카탈로그
        shared_ptr<const WeatherCatalog> _pWeatherCatalog; ///< 월드 상태가 쥔 것과 같은 판(스냅숏 — 날씨 상태가 그 판의 항목을 가리킨다)
        // 아래 넷은 손 본문이 `initializeExpedition` 으로 다시 연 뒤에 읽는다. 반사 칸은 그보다 먼저 읽혀 다시 열기가 지운다.
        PROPERTY( CustomState )
        Wallet _wallet; ///< 한 판의 회사 돈(원정이 빌린다)
        PROPERTY( CustomState )
        GameFlags _flags; ///< 한 판의 문 잠금(원정이 빌린다)
        PROPERTY( CustomState )
        optional<Inventory> _storage; ///< 우주선 창고(원정이 빌린다). 판을 열 때 만든다 — 원정이 있으면 창고도 있다
        PROPERTY( CustomState )
        optional<ScavengerExpedition> _expedition; ///< 판이 열렸을 때만 있다(위 셋을 빌린다)
        PROPERTY( RuntimeState )
        vector<ScavengerCommand> _listCommand{}; ///< 승무원마다 받아 둔 입력. 누름은 다음 걸음이 쓸 때까지 모이므로 키 틱에 남은 누름이 복원 뒤 다음 걸음에 쓰이게 싣는다. 수는 승무원 수와 같다(손 본문이 본다)
        PROPERTY( Transient )
        vector<ScavengerEvent> _listEvent; ///< 걸음마다 비워 다시 쓰는 알림 그릇
        PROPERTY( RuntimeState )
        vector<ScavengerThreat> _listThreat{};
        PROPERTY( RuntimeState )
        vector<ScavengerNoise> _listNoise{}; ///< 아직 들리는 소리
        PROPERTY( RuntimeState )
        uint32 _humanMask{ 0 }; ///< 사람이 잡은 승무원의 비트(승무원 0 은 늘 사람이라 넣지 않는다)
        PROPERTY( RuntimeState )
        vector<Countdown> _listStep{}; ///< 승무원마다 다음 걸음까지. 수는 승무원 수와 같다(손 본문이 본다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _fine{ 0 }; ///< 벌금을 낸 마지막 이륙의 벌금
        PROPERTY( RuntimeState, Min = 0 )
        int32 _threatKillCount{ 0 };
        PROPERTY( Transient )
        uint32 _remoteMask{ 0 }; ///< 지금 접속한 사람이 잡은 승무원의 비트(서버)
    };
} // namespace sw
