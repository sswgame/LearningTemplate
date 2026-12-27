/**
 * @file BattleRoyaleGameModeComponent.h
 * @brief 배틀로얄 키트(`Game_BattleRoyale`)의 디렉터 — 낙하(비행기 → 자유 낙하 → 낙하산) → 좁아지는 구역의 전투 → 결과 한 판을 진행합니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트 — `BattleRoyaleMatch` · `BattleRoyaleFlightPath` · `SkydiveBody` · `BattleRoyaleGroundItem`)을 들고 씬과 잇는다.
 *          입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_BattleRoyale` 의 `BattleRoyaleViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          0 번이 플레이어이고 나머지는 컴퓨터다(같은 분대의 동료 포함). 몸 · 사격은 여기서 최소로 둔다 — 평면을 걷고 사거리 안의 가장 가까운 보이는 적을 쏜다(명중 확률). 건물(씬의 정적 바디)은 걷기 · 시야를 막고 컴퓨터는 씬 내비메시의 길로 돌아간다(`BattleRoyaleSceneTerrain`). 구역 피해 · 기절 · 부활 · 전멸 · 순위는 키트 규칙이다.
 *          총은 기반 무기 표(`WeaponCatalog` · `ProjectileCatalog`)의 것이고 이 판이 쓰는 것은 `_listWeaponID`(나쁜 것부터)다. 모두 첫 총으로 시작해 바닥 · 보급 상자에서 더 나은 총과 탄(무기 표의 `ammo` 아이템)을 줍는다. 수치는 카탈로그(`BattleRoyaleCatalog`)와 씬 데이터다. 판이 끝나거나 플레이어 분대가 전멸하면 `_resultHold` 뒤 미니게임을 끝낸다(디렉터 계약 ③) — 이기면 결과 값 `money`(`_winReward`).
 *          장르 완결 루프 시나리오: `dev/game/automation/battle_royale/battle_royale_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleField.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleFlightPath.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleLootSpawnPoint.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleMatch.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleSceneTerrain.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleVehicle.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponHandling.h"
#include "Game/Framework/Runtime/Character/Movement/SkydiveBody.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Mark/PingBoard.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 판의 단계입니다(감시 값 `BattleRoyale.Phase` 가 이름을 읽는다). */
    ENUM()
    enum class BattleRoyalePhase : uint8
    {
        Drop = 0, ///< 비행기에서 내려 땅에 닿기까지(모두 닿으면 전투)
        Battle,   ///< 구역이 좁아지는 전투
        Ended,    ///< 판이 끝났거나 플레이어 분대가 전멸했다
    };

    /** @brief 플레이어가 어디까지 내렸는지입니다(감시 값 `BattleRoyale.PlayerDropStage` 가 이름을 읽는다). */
    ENUM()
    enum class BattleRoyaleDropPhase : uint8
    {
        OnPlane = 0, ///< 아직 비행기에서 내리지 않았다
        Falling,     ///< 낙하 중이다
        Landed,      ///< 땅에 닿았다
    };

    /** @brief 서버가 허용하는 시점입니다(PUBG 의 1인칭 전용 서버). */
    ENUM()
    enum class BattleRoyaleViewPolicy : uint8
    {
        Any = 0,   ///< 플레이어가 바꾼다(3인칭으로 시작)
        FirstOnly, ///< 1인칭 고정
        ThirdOnly, ///< 3인칭 고정
    };

    /** @brief 이번 프레임의 플레이어 입력입니다. `Held` 는 마지막 값이 남고, `Pressed` 는 다음 걸음이 쓸 때까지 모입니다. */
    struct BattleRoyaleCommand
    {
        float2 _move{};
        bool   _bFireHeld{ false };
        bool   _bUseHeld{ false };
        bool   _bLeanLeftHeld{ false };
        bool   _bLeanRightHeld{ false };
        bool   _bAimHeld{ false };        ///< 정조준
        bool   _bHoldBreathHeld{ false }; ///< 숨 참기(정조준하는 동안만 듣는다)
        bool   _bUsePressed{ false };     ///< 뛰어내리기 · 낙하산 · 차 타고 내리기 · 관전 대상 바꾸기
        bool   _bPronePressed{ false };   ///< 엎드리기 · 일어서기
        bool   _bViewPressed{ false };    ///< 1 · 3인칭 전환
        bool   _bThrowPressed{ false };   ///< 가진 투척물 던지기
        bool   _bItemPressed{ false };    ///< 가진 소모품 쓰기
        bool   _bSeatPressed{ false };    ///< 차 안에서 자리 바꾸기
    };

    /**
     * @class BattleRoyaleGameModeComponent
     * @brief 낙하 → 전투 → 결과를 플레이어 입력 명령과 컴퓨터 분대로 진행합니다.
     */
    REFLECT( Category = "BattleRoyale", DisplayName = "Battle Royale Game Mode", Tooltip = "Runs one BattleRoyale match: drop, shrinking zone fight and result; person 0 from input commands, the rest by the computer" )
    class SW_KIT_API BattleRoyaleGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPlayer      = 0;
        static constexpr int32 kPlayerSquad = 0;

        explicit BattleRoyaleGameModeComponent( GameObject& owner );
        ~BattleRoyaleGameModeComponent() override;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 누른 채인 것은 마지막 값으로 덮고, 새로 누름은 다음 걸음이 쓸 때까지 모읍니다.
         * @details 쓰기를 누른 채 기절한 동료 곁에 서 있으면 살린다. 1인칭에서는 좌우 축이 돌고 앞뒤 축이 보는 쪽으로 걷는다.
         *          입력은 믿지 않는다: 버튼과 이동 축만 받아 정조준 정도 · 숨 · 명중은 여기서 셈하고, 이동 축은 길이 1 로 자른다.
         * @return 판이 열렸고 끝나지 않아 입력을 받으면 true 입니다(`isAcceptingInput`). 이동 축이 유한하지 않으면 명령을 통째로 버리고 false 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( const BattleRoyaleCommand& command );

        // ---- 개발 명령(자동화 시나리오가 상황을 만든다) ----
        [[nodiscard]] FUNCTION( DevCommand = "br.give", Tooltip = "Give an item to the player inventory or weapon" ) bool giveItem( const hashed_string& itemID, int32 count );
        [[nodiscard]] FUNCTION( DevCommand = "br.place", Tooltip = "Move a landed person to a map position" ) bool placePerson( int32 person, float32 x, float32 y );
        [[nodiscard]] FUNCTION( DevCommand = "br.hurt", Tooltip = "Damage a person from another person (-1 = the environment)" ) bool hurtPerson( int32 victim, int32 attacker, float32 damage );
        [[nodiscard]] FUNCTION( DevCommand = "br.bomb", Tooltip = "Start a bombing zone at a map position" ) bool startBombing( float32 x, float32 y );
        [[nodiscard]] FUNCTION( DevCommand = "br.park", Tooltip = "Move a vehicle to a map position (may be outside the safe zone)" ) bool parkVehicle( int32 vehicle, float32 x, float32 y );
        FUNCTION( DevCommand = "br.hold", Tooltip = "1 keeps every computer person still and silent" )
        void holdBots( int32 bHeld ) { _bBotHeld = bHeld != 0 ? SW_TRUE : SW_FALSE; }
        [[nodiscard]] FUNCTION( DevCommand = "br.view_policy", Tooltip = "Change the view the match allows: 0 any, 1 first person only, 2 third person only" ) bool setViewPolicy( int32 policy );

        FUNCTION( Watch = "BattleRoyale.PlayerHealth", Tooltip = "Player health ratio, 0 to 1 (0 while downed)" )
        optional<float32> findPlayerHealth() const;
        FUNCTION( Watch = "BattleRoyale.PlayerArmor", Tooltip = "Durability left on the player helmet and vest" )
        optional<float32> findPlayerArmor() const;
        FUNCTION( Watch = "BattleRoyale.PlayerBagFree", Tooltip = "Empty inventory slots of the player" )
        optional<int32> findPlayerBagFree() const;
        FUNCTION( Watch = "BattleRoyale.PlayerAltitude", Tooltip = "Height of the player over the ground (m)" )
        optional<float32> findPlayerAltitude() const;
        FUNCTION( Watch = "BattleRoyale.Parachute", Tooltip = "1 while the player hangs under an open parachute" )
        optional<int32> findParachute() const;
        FUNCTION( Watch = "BattleRoyale.Blinded", Tooltip = "Seconds of flash blindness left on the player" )
        optional<float32> findPlayerBlind() const;
        FUNCTION( Watch = "BattleRoyale.Boost", Tooltip = "Seconds of energy drink left on the player" )
        optional<float32> findPlayerBoost() const;
        FUNCTION( Watch = "BattleRoyale.MoveSpeed", Tooltip = "Walking speed of the player with stance and drink (m/s)" )
        optional<float32> findPlayerMoveSpeed() const;
        FUNCTION( Watch = "BattleRoyale.EnemyVisible", Tooltip = "1 when the player can see the first enemy (person after the player squad)" )
        optional<int32> findEnemyVisible() const;
        FUNCTION( Watch = "BattleRoyale.EnemyHealth", Tooltip = "Health ratio of the first enemy, 0 to 1" )
        optional<float32> findEnemyHealth() const;

        // ---- 화면이 읽는 것 ----
        bool isFirstPerson() const { return _bFirstPerson == SW_TRUE; }
        /** @brief 1인칭 눈의 절대 자리(기울이기 · 엎드리기 반영)와 보는 요입니다. */
        AbsolutePosition getEyePosition( int32 person, float32& outYaw ) const;
        /** @brief 사람 @p person 의 조준선이 흔들린 각(라디안, x 오른쪽 · y 위)입니다. 정조준하지 않으면 0 입니다. */
        float2 computeAimSway( int32 person ) const;
        bool   isPersonProne( int32 person ) const;
        /** @brief 화면이 섬광에 먼 정도(0..1)입니다. */
        float32                            computeBlindRatio( int32 person ) const;
        const vector<BattleRoyaleHazard>&  getHazards() const { return _listHazard; }
        const vector<BattleRoyaleVehicle>& getVehicles() const { return _listVehicle; }
        /** @brief 마지막으로 들린 총성 · 발소리의 방향 표시입니다. 없으면 빈 글입니다. */
        void formatHeard( fixed_string<constant::buffer::kMax64>& outText ) const;
        /** @brief 플레이어 처지 한 줄(자세 · 차 · 가진 투척물과 소모품)입니다. */
        void formatStatus( fixed_string<constant::buffer::kMax128>& outText ) const;
        /** @brief 데스캠 동안 나를 죽인 사람입니다. 데스캠이 아니면 없음입니다. */
        optional<int32> findDeathcamTarget() const;
        /** @brief 지금 핑을 찍을 것 — 보이는 적, 곁의 아이템, 폭격 구역, 아니면 앞쪽 이동 지점입니다. */
        void describePing( PingKind& outKind, float3& outPosition ) const;

        FUNCTION( Watch = "BattleRoyale.FirstPerson", Tooltip = "1 while the player looks in first person" )
        int32 getFirstPersonWatch() const { return isFirstPerson() ? 1 : 0; }
        FUNCTION( Watch = "BattleRoyale.Prone", Tooltip = "1 while the player is prone" )
        int32 getProneWatch() const { return isPersonProne( kPlayer ) ? 1 : 0; }
        FUNCTION( Watch = "BattleRoyale.Lean", Tooltip = "Lean of the player, -1 left to 1 right" )
        float32 getLeanWatch() const { return _listPerson.empty() ? 0.0f : _listPerson[kPlayer]._handling.getLeanBlend(); }
        FUNCTION( Watch = "BattleRoyale.AdsBlend", Tooltip = "How far the player aims down the sights, 0 to 1" )
        float32 getAimBlend() const { return _listPerson.empty() ? 0.0f : _listPerson[kPlayer]._handling.getAimBlend(); }
        FUNCTION( Watch = "BattleRoyale.Breath", Tooltip = "Breath the player has left to steady the aim, 0 to 1" )
        float32 getBreath() const { return _listPerson.empty() ? 0.0f : _listPerson[kPlayer]._handling.getBreath(); }
        FUNCTION( Watch = "BattleRoyale.Hazards", Tooltip = "Thrown, burning, smoking and bombing areas" )
        int32 getHazardCount() const { return static_cast<int32>( _listHazard.size() ); }
        FUNCTION( Watch = "BattleRoyale.Vehicle", Tooltip = "Vehicle index the player sits in, -1 on foot" )
        int32 getPlayerVehicle() const { return findVehicleOf( kPlayer ).value_or( constant::invalid_index::kInt32 ); }
        FUNCTION( Watch = "BattleRoyale.Driving", Tooltip = "1 while the player is the driver" )
        int32 getDrivingWatch() const { return isDriver( kPlayer ) ? 1 : 0; }
        FUNCTION( Watch = "BattleRoyale.Fuel", Tooltip = "Fuel of the first vehicle" )
        float32 getFirstVehicleFuel() const { return _listVehicle.empty() ? 0.0f : _listVehicle.front()._fuel; }
        FUNCTION( Watch = "BattleRoyale.VehicleDamage", Tooltip = "Engine and tire damage of the first vehicle" )
        float32 getFirstVehicleDamage() const;
        FUNCTION( Watch = "BattleRoyale.LongShotScale", Tooltip = "Hit chance scale of the held weapon on a standing enemy 60 m away" )
        float32 getLongShotScale() const;
        FUNCTION( Watch = "BattleRoyale.Attachments", Tooltip = "Attachments on the player weapon" )
        int32 getAttachmentCount() const { return _listPerson.empty() ? 0 : static_cast<int32>( _listPerson[kPlayer]._listAttachmentID.size() ); }
        FUNCTION( Watch = "BattleRoyale.CrateItems", Tooltip = "Item piles left in death crates" )
        int32 countCrateItems() const;

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 끝나지 않아 입력 명령을 받으면 true 입니다. */
        bool isAcceptingInput() const override { return isStarted() && _phase != BattleRoyalePhase::Ended; }
        /** @brief 열린 판입니다. 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireMatch`). */
        const BattleRoyaleMatch&              getMatch() const { return requireMatch(); }
        const vector<BattleRoyaleGroundItem>& getGroundItems() const { return _listGroundItem; }
        /** @brief 바닥 무더기 목록이 바뀔 때마다 늘어나는 번호입니다 — 뷰가 다시 세울지 정한다. */
        uint32 getGroundItemRevision() const { return _groundItemRevision; }
        int32  getPersonCount() const { return static_cast<int32>( _listPerson.size() ); }
        /** @brief 사람의 절대 자리입니다(비행기 · 낙하 높이 포함). 없는 번호면 원점입니다. */
        AbsolutePosition getPersonPosition( int32 person ) const;
        /** @brief 판 좌표(0..맵 크기)의 자리를 땅 위의 절대 자리로 옮깁니다. */
        AbsolutePosition toAbsolute( const float2& mapPosition ) const { return AbsolutePosition::fromGround( mapPosition, _groundHeight ); }
        /** @brief 플레이어의 체력 비율(0..1, 기절 중이면 0)입니다. */
        float32 computePlayerHealthRatio() const;
        bool    isPlayerDowned() const;
        /** @brief 카메라가 따라가는 사람입니다. 플레이어가 죽으면 관전 대상(쓰기를 누를 때마다 다음 사람)입니다. */
        FUNCTION( Watch = "BattleRoyale.CameraPerson", Tooltip = "Person the camera follows (the player until dead, then the spectated person)" )
        int32 getCameraPerson() const;
        /** @brief 플레이어가 든 총의 아이템입니다(표시 이름의 원본). 판이 열리기 전이면 nullptr 입니다. */
        const ItemDef* findPlayerWeaponItem() const;
        FUNCTION( Watch = "BattleRoyale.PlayerMagazine", Tooltip = "Rounds in the player weapon" )
        int32 getPlayerMagazine() const { return _listPerson.empty() ? 0 : _listPerson[kPlayer]._weapon.getMagazineAmmo(); }
        /** @brief 플레이어가 든 총에 더 넣을 탄(예비탄과 인벤토리)입니다. */
        int32 getPlayerSpareAmmo() const { return _listPerson.empty() ? 0 : countSpareAmmo( kPlayer ); }
        FUNCTION( Watch = "BattleRoyale.Phase", Tooltip = "BattleRoyalePhase name of the battle royale match" )
        BattleRoyalePhase getPhase() const { return _phase; }
        FUNCTION( Watch = "BattleRoyale.Remaining", Tooltip = "People not dead (downed included)" )
        optional<int32> findRemaining() const { return _match.transform( &BattleRoyaleMatch::countRemainingPlayers ); }
        FUNCTION( Watch = "BattleRoyale.ZoneRadius", Tooltip = "Radius of the safe zone (m)" )
        optional<float32> findZoneRadius() const
        {
            return _match.transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getRadius(); } );
        }
        FUNCTION( Watch = "BattleRoyale.ZoneCenterX", Tooltip = "X of the current safe zone centre" )
        optional<float32> findZoneCenterX() const
        {
            return _match.transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getCenter()._x; } );
        }
        /** @brief 다음 안전 구역의 중심입니다. 판을 열 때 판 씨앗으로 고르므로 씨앗이 같으면 판마다 같다(`WorldSeed`). */
        FUNCTION( Watch = "BattleRoyale.NextZoneX", Tooltip = "X of the next safe zone centre (the same every match opened with the same seed)" )
        optional<float32> findNextZoneX() const
        {
            return _match.transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getNextCenter()._x; } );
        }
        FUNCTION( Watch = "BattleRoyale.NextZoneY", Tooltip = "Y of the next safe zone centre (the same every match opened with the same seed)" )
        optional<float32> findNextZoneY() const
        {
            return _match.transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getNextCenter()._y; } );
        }
        FUNCTION( Watch = "BattleRoyale.PlayerDropStage", Tooltip = "BattleRoyaleDropPhase name of the player" )
        BattleRoyaleDropPhase getPlayerDropPhase() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;
        /** @brief 지금 시즌 단계까지의 보상 합(카탈로그 `<Season><Reward>`)을 결과 값으로 냅니다. 이미 준 몫은 받는 쪽이 뺀다(`MinigameResultValue::addCumulative`). */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;

    private:
        /** @brief 사람 하나의 몸입니다(체력 · 장비 · 판 자리는 키트 판이 가진다). 번호는 `BattleRoyaleMatch` 의 사람 번호다. */
        struct Person
        {
            SkydiveBody    _skydiver{};
            WeaponState    _weapon{};
            vector<float2> _listRoute{}; ///< 컴퓨터가 지날 길의 점 — 다음 생각에 다시 구하므로 싣지 않는다(아래도)
            Countdown      _routeHold{};
            float32        _jumpTime{ 0.0f };    ///< 컴퓨터가 뛰어내릴 비행 시각(초)
            int32          _weaponIndex{ 0 };    ///< 든 총(`_listWeaponID` 의 자리 — 클수록 낫다)
            uint8          _bJumped{ SW_FALSE }; ///< 비행기에서 내렸다

            WeaponHandling        _handling{};         ///< 정조준 · 숨 · 흔들림 · 좌우 기울여 보기
            vector<hashed_string> _listAttachmentID{}; ///< 단 부착물(총을 바꿔 들면 새 총에 다시 단다)
            float32               _yaw{ 0.0f };        ///< 보는 방향(라디안)
            float32               _blind{ 0.0f };      ///< 섬광에 먼 남은 시간
            float32               _boost{ 0.0f };      ///< 음료가 남은 시간
            uint8                 _bProne{ SW_FALSE };
        };

        /** @brief 열린 판입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const BattleRoyaleMatch& requireMatch() const { return _match.value( SW_FUNCTION_SIGNATURE ); }
        BattleRoyaleMatch&       requireMatch() { return _match.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 씬 데이터의 분대로 판을 엽니다. 카탈로그 · 분대 구성이 틀리면 오류를 남기고 없음입니다. */
        [[nodiscard]] optional<BattleRoyaleMatch> makeMatch() const;
        /** @brief `_listWeaponID` 의 총마다 기본 탄 · 장비 아이템 · 탄 아이템이 표에 있는지 봅니다. 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateWeapons() const;
        /** @brief 이 판의 씨앗(`_matchSeed`)과 카탈로그로 비행 경로를 정합니다. 비행 설정이 범위 밖이면 false 입니다. */
        [[nodiscard]] bool makeFlightPath();
        /** @brief 비행 경로와 뛰어내릴 시각 · 첫 총을 정하고 바닥 전리품을 놓습니다. */
        [[nodiscard]] bool prepareDrop();
        void               stepDrop( StepSeconds step );
        void               stepBattle( StepSeconds step );
        /** @brief 땅에 닿은 사람 @p person 을 맵 안의 설 자리(건물 안이면 그 곁)로 판에 알립니다. */
        void landPerson( int32 person );
        void stepPlayer( float32 deltaTime );
        /** @brief 컴퓨터 하나의 걸음 — 구역 안으로, 기절한 동료에게, 가까운 적에게 순으로 움직이고 닿으면 쏜다. */
        void stepBot( int32 person, StepSeconds step );
        /** @brief 컴퓨터 @p person 을 @p goal 로 가는 내비메시 길을 따라 한 걸음 옮깁니다. 길은 `_botRouteInterval` 마다 다시 구한다. */
        void walkRoute( int32 person, const float2& goal, StepSeconds step );
        /** @brief @p person 을 @p direction 으로 한 걸음 옮깁니다. 건물에 막히면 미끄러지고 맵 밖으로 나가지 않는다. */
        void movePerson( int32 person, const float2& direction, float32 speed, float32 deltaTime );
        /** @brief 사거리 안의 가장 가까운 보이는 적에게 방아쇠를 당깁니다. 알마다 명중 확률로 맞힌다(퍼짐 광선은 쓰지 않는다 — 사람은 바디가 없다. 퍼짐 · 흔들림은 확률 배율 `computeHitScale` 에 든다). */
        void fire( int32 person, bool bTriggerJustPressed, float32 hitChance );
        /** @brief 총 @p weaponIndex 를 탄창을 채워 듭니다(예비탄 없음). 표에 없는 총이면 false 입니다. */
        [[nodiscard]] bool equipWeapon( Person& inoutPerson, int32 weaponIndex ) const;
        /** @brief 아이템 @p itemID 가 나타내는 총의 자리입니다. 이 판의 총이 아니면 없음입니다. */
        optional<int32> findWeaponIndex( const hashed_string& itemID ) const;
        /** @brief 이 판의 총이 쓰는 탄 아이템이면 true 입니다. */
        bool isAmmoItem( const hashed_string& itemID ) const;
        /** @brief 총의 시간을 흘리고, 빈 탄창은 인벤토리의 탄으로 재장전을 시작합니다. */
        void updateWeapon( int32 person, StepSeconds step );
        /** @brief 탄창이나 더 넣을 탄이 있으면 true 입니다. */
        bool canShoot( int32 person ) const { return _listPerson[static_cast<size_t>( person )]._weapon.getMagazineAmmo() > 0 || countSpareAmmo( person ) > 0; }
        /** @brief 든 총에 더 넣을 탄(예비탄과 인벤토리의 탄 아이템)입니다. */
        int32 countSpareAmmo( int32 person ) const;
        /** @brief 컴퓨터가 가지러 갈 만한 무더기(더 나은 총, 든 총의 모자란 탄) 가운데 @p range 안의 가장 가까운 자리입니다. 탄은 그 무더기의 품질로 가방에 자리가 있을 때만 고른다(주울 수 없는 무더기 앞에 서 있지 않는다). */
        FUNCTION( DevOnly )
        optional<float2> findWantedItem( int32 person, float32 range ) const;
        /** @brief 닿는 바닥 무더기를 줍고 치웁니다. */
        void pickUpItems( int32 person );
        /** @brief 무더기 하나를 줍습니다 — 더 나은 총은 바꿔 들고, 탄은 인벤토리에, 방어구 · 가방은 빈 자리에. 줍지 못하면 false 입니다(바닥에 남는다). */
        [[nodiscard]] bool tryTakeItem( int32 person, const BattleRoyaleGroundItem& item );

        /** @brief @p range 안에서 @p isCandidate( 사람 ) 이 고른 가장 가까운 다른 사람입니다. 조건은 지금까지의 가장 가까운 사람보다 가까울 때만 묻는다(시야 광선을 아낀다). */
        template <typename TPredicate>
        optional<int32> findNearestPerson( int32 person, float32 range, TPredicate isCandidate ) const;
        /** @brief 맵 어디든 가장 가까운 선 적입니다(보이지 않아도). */
        optional<int32> findNearestEnemy( int32 person ) const;
        optional<int32> findVisibleEnemy( int32 person, float32 range ) const;
        optional<int32> findDownedMate( int32 person, float32 range ) const;
        /** @brief 사람 @p person 의 자리에서 나는 소리를 쌓습니다(플레이어 자신이 아닌 사람의 소리도 들린다). */
        void queuePersonSound( const hashed_string& eventName, int32 person );
        /** @brief 사람 @p person 의 총에서 이번 걸음에 난 소리(무기 표)를 그 자리에서 쌓습니다. */
        void queueWeaponSound( int32 person );
        void settle();
        void finishGame();

        // ---- 자세 · 투척물 · 폭격 · 차량 · 감지 ----
        /** @brief 새 판의 위험 지대 · 차 · 데스캠 · 들은 소리를 비우고 차를 세웁니다. */
        void resetField();
        /** @brief 허용한 시점(`_viewPolicy`)의 처음 시점으로 맞춥니다. */
        void applyViewPolicy() { _bFirstPerson = _viewPolicy == BattleRoyaleViewPolicy::FirstOnly ? SW_TRUE : SW_FALSE; }
        /** @brief 플레이어의 자세 · 방향을 입력으로 바꾸고 걸어갈 방향(길이 1 이하)을 돌려줍니다. */
        float2 updateStance( float32 deltaTime );
        /** @brief 눌러 둔 던지기 · 소모품 · 타고 내리기 · 자리 바꾸기를 합니다. */
        void    handlePlayerActions();
        void    throwItem( int32 person );
        void    useConsumable( int32 person );
        void    boardOrLeave( int32 person );
        void    stepField( StepSeconds step );
        void    applyRadialDamage( const BattleRoyaleBlast& blast );
        void    driveVehicle( int32 vehicleIndex, const float2& direction, float32 deltaTime );
        float32 computeMoveSpeed( int32 person, float32 baseSpeed ) const;
        /** @brief @p shooter 가 @p target 을 @p distance 에서 맞힐 확률 배율(탄도 · 정조준에 따른 퍼짐과 흔들림 · 자세 · 탑승)입니다. */
        float32 computeHitScale( int32 shooter, int32 target, float32 distance ) const;
        bool    canSee( int32 viewer, const float2& from, const BattleRoyalePlayer& other, int32 otherIndex ) const;
        void    reportShotNoise( int32 shooter );
        void    reportStepNoise( int32 walker );
        /** @brief 죽은 사람의 가진 것을 그 자리의 상자로 놓습니다. */
        void dropCrate( int32 person );
        /** @brief 이번 판의 전적 · 경험치를 계정 통계에 적고 단계를 맞춥니다. */
        void recordSeason( bool bWon );
        /** @brief 계정 통계의 경험치로 시즌 단계를 다시 셈해 단계 통계(업적 `season_tier_ten` 이 본다)에 올립니다. 판을 열 때도 불러, 단계 규칙이 바뀐 뒤의 기록이 다음 판의 끝을 기다리지 않게 한다. */
        void               syncSeasonTier();
        optional<int32>    findVehicleOf( int32 person ) const;
        bool               isDriver( int32 person ) const;
        optional<int32>    findNearbyVehicle( const float2& position ) const;
        [[nodiscard]] bool attachItem( Person& inoutPerson, const hashed_string& itemID ) const;

    private:
        PROPERTY( Category = "Squads", DisplayName = "Squad Count", Min = 2 )
        int32 _squadCount{ 3 };
        PROPERTY( Category = "Squads", DisplayName = "Squad Size", Min = 1 )
        int32 _squadSize{ 2 };
        PROPERTY( Category = "Match", DisplayName = "Seed", Tooltip = "Seed of the zone, the flight, the loot and the computer people (not 0)", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( RuntimeState )
        uint32 _matchSeed{ 1 }; ///< 이 판의 씨앗(`startGame` 이 `_seed` 에서 정한다 — 서버 월드는 난수라 싣는다: 다시 읽은 판이 같은 비행 경로 · 구역으로 열린다)
        PROPERTY( Category = "Match", DisplayName = "Ground Height", Units = m )
        float32 _groundHeight{ 0.0f };
        PROPERTY( Category = "People", DisplayName = "Player Speed", Min = 0.1, Units = "m/s" )
        float32 _playerSpeed{ 5.0f };
        PROPERTY( Category = "People", DisplayName = "Bot Speed", Min = 0.1, Units = "m/s" )
        float32 _botSpeed{ 4.0f };
        PROPERTY( Category = "People", DisplayName = "Body Radius", Tooltip = "Radius of the walking body that buildings stop", Min = 0.05, Units = m )
        float32 _bodyRadius{ 0.35f };
        PROPERTY( Category = "People", DisplayName = "Eye Height", Tooltip = "Height of sight and fire lines - lower cover does not block them", Min = 0.1, Units = m )
        float32 _eyeHeight{ 1.2f };
        PROPERTY( Category = "People", DisplayName = "Bot Route Interval", Tooltip = "Seconds between two navmesh routes of one computer person", Min = 0.05, Units = s )
        Duration _botRouteInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Weapon", DisplayName = "Weapons", Tooltip = "Weapons of this match, worst first - everyone starts with the first and picks up better ones (weapon table ids, each with an item and an ammo item)" )
        vector<CatalogKey<WeaponDef>> _listWeaponID{};
        PROPERTY( Category = "Weapon", DisplayName = "Start Reserve Ammo", Min = 0 )
        int32 _startReserveAmmo{ 24 };
        PROPERTY( Category = "Weapon", DisplayName = "Player Hit Chance", Min = 0.0, Max = 1.0 )
        float32 _playerHitChance{ 0.75f };
        PROPERTY( Category = "Weapon", DisplayName = "Bot Hit Chance", Min = 0.0, Max = 1.0 )
        float32 _botHitChance{ 0.3f };
        PROPERTY( Category = "Weapon", DisplayName = "Head Chance", Tooltip = "Chance that a hit lands on the head (the helmet absorbs) instead of the body", Min = 0.0, Max = 1.0 )
        float32 _headChance{ 0.2f };
        PROPERTY( Category = "Weapon", DisplayName = "Limb Chance", Tooltip = "Chance that a hit that missed the head lands on a limb (armor does not absorb it) instead of the body; 0 = never, and the random sequence is not drawn", Min = 0.0, Max = 1.0 )
        float32 _limbChance{ 0.0f };
        PROPERTY( Category = "Use", DisplayName = "Pickup Radius", Min = 0.1, Units = m )
        float32 _pickupRadius{ 1.5f };
        PROPERTY( Category = "Use", DisplayName = "Revive Range", Min = 0.1, Units = m )
        float32 _reviveRange{ 1.5f };
        PROPERTY( Category = "Use", DisplayName = "Bot Rescue Range", Tooltip = "A computer person walks to a downed squad mate inside this range", Min = 0.1, Units = m )
        float32 _botRescueRange{ 20.0f };
        PROPERTY( Category = "Use", DisplayName = "Bot Loot Range", Tooltip = "A computer person walks to a better weapon or missing ammo inside this range", Min = 0.1, Units = m )
        float32 _botLootRange{ 40.0f };
        PROPERTY( Category = "Loot", DisplayName = "Loot Data", Tooltip = "Loot catalog of the loot spots and supply drops (required when any is placed)" )
        AssetRef<LootCatalog> _lootDataPath;
        PROPERTY( Category = "Loot", DisplayName = "Loot Spot Kind", Tooltip = "LootSpot id (catalog) of every loot position" )
        hashed_string _lootSpotKind{};
        PROPERTY( Category = "Loot", DisplayName = "Loot Positions", Tooltip = "Map positions of the loot spots", Units = m )
        vector<float2> _listLootPosition{};
        PROPERTY( Required, Category = "Sound", DisplayName = "BattleRoyaleEventKind Sounds", Tooltip = "Sound event per BattleRoyaleEventKind; an empty value is silent (every key must be written)" )
        EnumArray<BattleRoyaleEventKind, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Jump Sound" )
        hashed_string _jumpSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Parachute Sound" )
        hashed_string _parachuteSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Weapon Taken Sound" )
        hashed_string _weaponTakenSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Item Taken Sound" )
        hashed_string _itemTakenSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Supply Drop Sound" )
        hashed_string _supplyDropSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Zone Revealed Sound" )
        hashed_string _zoneRevealedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Zone Shrink Sound" )
        hashed_string _zoneShrinkSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Final Zone Sound" )
        hashed_string _finalZoneSound;
        PROPERTY( Category = "Sound", DisplayName = "Explosion Sound" )
        hashed_string _blastSound;
        PROPERTY( Category = "Sound", DisplayName = "Far Gunshot Sound", Tooltip = "Played for a shot farther than the far-shot distance; empty is silent" )
        hashed_string _farShotSound;
        PROPERTY( Category = "View", DisplayName = "View Policy", Tooltip = "First or third person the server allows" )
        BattleRoyaleViewPolicy _viewPolicy{ BattleRoyaleViewPolicy::Any };
        PROPERTY( Category = "Vehicle", DisplayName = "Vehicle Positions", Tooltip = "Map positions of the parked vehicles", Units = m )
        vector<float2> _listVehiclePosition{};
        PROPERTY( Category = "Use", DisplayName = "Deathcam Time", Min = 0.0, Units = s )
        Duration _deathcamTime{ Duration::fromSeconds( 4 ) };

        BoundAssetRef<BattleRoyaleCatalog> _pCatalog;
        BoundAssetRef<WeaponCatalog>       _pWeaponCatalog;
        BoundAssetRef<ProjectileCatalog>   _pProjectileCatalog;
        BoundAssetRef<ItemCatalog>         _pItemCatalog;
        BoundAssetRef<LootCatalog>         _pLootCatalog; ///< 전리품 지점 · 보급 상자가 있을 때만 있다
        PROPERTY( Transient )
        BattleRoyaleSceneTerrain _terrain; ///< 판(`_match`)이 빌린다 — 먼저 만들고 나중에 사라진다
        PROPERTY( CustomState )
        optional<BattleRoyaleMatch> _match; ///< 열린 판만 있다. 읽을 때는 카탈로그로 다시 연 판에 읽는다(`optionalValue`)
        PROPERTY( Transient )
        BattleRoyaleFlightPath _flightPath; ///< 씨앗과 카탈로그로 정해진다 — 싣지 않는다
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( CustomState )
        vector<Person> _listPerson; ///< 낙하 수치(카탈로그)와 든 총(무기 표)을 먼저 세운 뒤 읽으므로 손 본문이 싣는다
        PROPERTY( RuntimeState )
        vector<BattleRoyaleGroundItem> _listGroundItem{}; ///< 개수 바닥 1 은 `BattleRoyaleGroundItem::_count` 의 `PROPERTY( Min )` 이 본다
        PROPERTY( Transient )
        vector<BattleRoyaleEvent> _listEvent;
        PROPERTY( Transient )
        vector<BattleRoyaleZoneEvent> _listZoneEvent;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _flightTime{ 0.0f };
        PROPERTY( Transient )
        int32 _spectatorTarget{ constant::invalid_index::kInt32 }; ///< 죽은 뒤 고른 관전 대상(없음 값이면 아직 고르지 않음). 클라이언트의 화면 선택이라 싣지 않는다
        PROPERTY( RuntimeState )
        BattleRoyalePhase _phase{ BattleRoyalePhase::Drop };
        PROPERTY( Transient )
        uint32 _groundItemRevision; ///< 뷰가 다시 세울지 정하는 번호라 싣지 않고, 읽으면 하나 올린다
        PROPERTY( RuntimeState )
        vector<BattleRoyaleHazard> _listHazard{};
        PROPERTY( RuntimeState )
        vector<BattleRoyaleVehicle> _listVehicle{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _fieldRandom{}; ///< 폭격 · 차량 판정의 난수. `_random` 과 갈라 앞의 사람 판정 수열을 바꾸지 않는다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _bombingIndex{ 0 }; ///< 다음 폭격 시각의 자리
        PROPERTY( RuntimeState, Watch = "BattleRoyale.Killer", Tooltip = "Person who killed the player, -1 while alive or killed by the environment" )
        int32 _killer{ constant::invalid_index::kInt32 };
        PROPERTY( RuntimeState )
        Countdown _deathcam{};
        PROPERTY( Transient )
        Countdown _heardHold{}; ///< 아래 넷은 화면 표시라 싣지 않는다
        PROPERTY( Transient )
        float2 _heardPosition{};
        PROPERTY( Transient, ReadOnly, Watch = "BattleRoyale.ShotsHeard", Tooltip = "Gunshots the player heard" )
        int32 _shotsHeard{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "BattleRoyale.StepsHeard", Tooltip = "Footsteps the player heard" )
        int32 _stepsHeard{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "BattleRoyale.SeasonXP", Tooltip = "Battle pass experience this match gave" )
        int32 _seasonXP{ 0 };
        // 시즌 단계는 계정 통계(`PlayerStatsSubsystem`)에서 온다. 판의 규칙이 읽지 않고 계정마다 달라 상태에 싣지 않는다(실으면 다른 계정의 재생이 갈린다).
        PROPERTY( Transient, ReadOnly, Watch = "BattleRoyale.SeasonTier", Tooltip = "Battle pass tier of this account, read when a match opens and when it ends" )
        int32 _seasonTier{ 0 };
        PROPERTY( Transient )
        BattleRoyaleCommand _command{}; ///< 누른 채인 값과 다음 걸음이 쓸 누름 — 클라이언트 입력이라 싣지 않는다
        PROPERTY( Transient )
        uint8 _bFireQueued : 1; ///< 다음 걸음이 쓸 사격 누름(반자동 총)
        PROPERTY( RuntimeState )
        uint8 _bFirstPerson : 1;
        PROPERTY( Transient )
        uint8 _bHeardShot : 1;
        PROPERTY( Transient )
        uint8                  _bBotHeld : 1; ///< 시나리오가 컴퓨터를 세워 둔다(`br.hold`)
        [[maybe_unused]] uint8 _reserved : 4;

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<BattleRoyaleGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
