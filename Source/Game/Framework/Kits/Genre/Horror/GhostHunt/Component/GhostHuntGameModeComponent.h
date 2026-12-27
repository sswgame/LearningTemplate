/**
 * @file GhostHuntGameModeComponent.h
 * @brief 유령 사냥 키트(`Game_GhostHunt`)의 디렉터 — 저택 한 채를 진행합니다. 규칙은 키트의 저택(`GhostMansion`)과 싸움(`GhostEncounter`)이고, 방은 방 그래프(`AreaGraph`)의 사각형입니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트)을 들고 씬과 잇는다. 입력 읽기 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_GhostHunt`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          플레이어는 방 사각형 안을 걷고 이어진 방으로 넘어간다. 잠긴 길을 밀면 그 연결의 종류(`Link type`)를 열쇠 문 id 로 열어 본다. 유령은 나타나면 플레이어 쪽으로 다가오고,
 *          흡입되는 동안 도망 방향으로 플레이어를 끈다. 유령이 정해진 방의 불을 모두 켜면 이기고, 체력이 다하면 진다.
 *          한 판의 지갑 · 깃발 · 가방은 디렉터가 가지며 바탕 판에는 모은 동전만 결과로 나간다. 자리는 모두 절대 자리다.
 *          시나리오: `dev/game/automation/ghost_hunt/ghost_hunt_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostEncounter.h"
#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostMansion.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 플레이어가 한 걸음에 내는 명령입니다. 디렉터의 상태 칸(받아 둔 입력)으로 실린다. */
    REFLECT()
    struct SW_KIT_API GhostHuntCommand
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _move{ 0.0f, 0.0f };
        PROPERTY()
        uint8 _bLight : 1; ///< 손전등을 비추고 있다
        PROPERTY()
        uint8 _bStrobe : 1; ///< 스트로브를 모으고 있다(떼면 터진다)
        PROPERTY()
        uint8 _bVacuum : 1; ///< 청소기를 켜고 있다
        PROPERTY()
        uint8                  _bUseTriggered : 1; ///< 서지 · 가구 뒤지기
        [[maybe_unused]] uint8 _reserved      : 4;

        GhostHuntCommand()
            : _bLight{ SW_FALSE }
            , _bStrobe{ SW_FALSE }
            , _bVacuum{ SW_FALSE }
            , _bUseTriggered{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @class GhostHuntGameModeComponent
     * @brief 방마다 유령을 기절시켜 빨아들이고 불을 켜며 열쇠로 다음 방을 여는 저택 한 채를 입력 명령으로 진행합니다.
     */
    REFLECT( Category = "GhostHunt", DisplayName = "Ghost Hunt Game Mode",
             Tooltip = "Runs one ghost mansion: rooms of the area graph, ghosts stunned by light and caught by the vacuum, keys and doors, until every room is lit" )
    class SW_KIT_API GhostHuntGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit GhostHuntGameModeComponent( GameObject& owner );
        ~GhostHuntGameModeComponent() override;

        void               collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;
        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 다음 걸음이 씁니다(이동 · 누르고 있음은 마지막 값, 누름은 걸음이 쓸 때까지 모은다).
         * @return 판이 진행 중이면 true 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( const GhostHuntCommand& command );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 저택입니다. 판을 열기 전에 부르면 오류로 멈춥니다. */
        const GhostMansion& getMansion() const { return requireMansion(); }
        const AreaGraph&    getGraph() const { return _graph; }
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const GhostCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief 판이 열렸고 결과가 나지 않았으면 true 입니다. */
        bool isAcceptingInput() const override { return isMatchInProgress(); }
        /** @brief 플레이어의 절대 자리입니다. */
        AbsolutePosition getPlayerPosition() const { return AbsolutePosition::fromGround( _playerPosition ); }
        /** @brief 바라보는 쪽(XZ 단위 벡터)입니다. */
        float3 getFacing() const { return float3::fromHorizontal( _facing ); }
        bool   isLightOn() const { return _command._bLight == SW_TRUE; }
        /** @brief 지금 지날 수 있는 연결이면 true 입니다(잠긴 문은 false). */
        bool isLinkOpen( const AreaLink& link ) const { return _graph.canTraverse( link._from, link._to, _flags ); }
        /** @brief 가구 @p furniture 의 지도 자리입니다 — 방의 안쪽 벽(+Z)을 따라 카탈로그 순서로 놓인다. 방이 없으면 원점입니다. */
        float2 computeFurniturePosition( const GhostFurnitureDef& furniture ) const;
        // 아래 읽기는 판을 연 뒤에만 부른다(열기 전이면 멈춘다). 감시 값(`find…`)은 열기 전에 값이 없다.
        int32 getRemainingGhosts() const { return requireMansion().getEncounter().countRemaining(); }
        FUNCTION( Watch = "GhostHunt.Remaining", Tooltip = "Ghosts left in the current room" )
        optional<int32> findRemainingGhosts() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::getRemainingGhosts ); }
        /** @brief 유령이 정해진 방(카탈로그의 방) 가운데 불이 켜진 수입니다. */
        int32 countLitRooms() const;
        FUNCTION( Watch = "GhostHunt.LitRooms", Tooltip = "Rooms whose light is on" )
        optional<int32> findLitRooms() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::countLitRooms ); }
        int32           countRooms() const;
        int32           getCoins() const;
        FUNCTION( Watch = "GhostHunt.Coins", Tooltip = "Coins collected" )
        optional<int32> findCoins() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::getCoins ); }
        FUNCTION( Watch = "GhostHunt.Keys", Tooltip = "Keys in the bag" )
        int32   getKeyCount() const { return _bag.has_value() ? _bag->getSlotCount() - _bag->countEmptySlots() : 0; }
        float32 getHealthRatio() const;
        FUNCTION( Watch = "GhostHunt.PlayerX", Tooltip = "Absolute X of the player (m)" )
        float32 getPlayerX() const { return _playerPosition._x; }
        FUNCTION( Watch = "GhostHunt.PlayerZ", Tooltip = "Absolute Z of the player (m)" )
        float32 getPlayerZ() const { return _playerPosition._y; }
        bool    isSucking() const { return requireMansion().getEncounter().getSuctionTarget() != 0; }
        FUNCTION( Watch = "GhostHunt.Sucking", Tooltip = "1 while a ghost is in the vacuum" )
        optional<bool> findSucking() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::isSucking ); }
        FUNCTION( Watch = "GhostHunt.GhostState", Tooltip = "GhostState name of the first ghost left in the room; absent when none is left" )
        optional<GhostState> findGhostState() const;
        FUNCTION( Watch = "GhostHunt.GhostHealth", Tooltip = "Health of the first ghost left in the room; absent when none is left" )
        optional<float32> findGhostHealth() const;
        float32           getStrobeCharge() const { return requireMansion().getEncounter().getStrobeCharge(); }
        FUNCTION( Watch = "GhostHunt.StrobeCharge", Tooltip = "Seconds the strobe has charged" )
        optional<float32> findStrobeCharge() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::getStrobeCharge ); }
        float32           getSurgeGauge() const { return requireMansion().getEncounter().getSurgeGauge(); }
        FUNCTION( Watch = "GhostHunt.SurgeGauge", Tooltip = "Surge gauge of the vacuum (0 to 1)" )
        optional<float32> findSurgeGauge() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::getSurgeGauge ); }
        int32             getVacuumStage() const { return requireMansion().getEncounter().getVacuumStage(); }
        FUNCTION( Watch = "GhostHunt.VacuumStage", Tooltip = "Upgrade stage of the vacuum (0 at the start)" )
        optional<int32> findVacuumStage() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::getVacuumStage ); }
        int32           countCaughtHidingGhosts() const { return requireMansion().countCaughtHidingGhosts(); }
        FUNCTION( Watch = "GhostHunt.BooCaught", Tooltip = "Hiding ghosts caught" )
        optional<int32> findCaughtHidingGhosts() const { return _mansion.transformWith( *this, &GhostHuntGameModeComponent::countCaughtHidingGhosts ); }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "ghosthunt.hurt", Tooltip = "Take health from the player" ) bool hurtPlayer( float32 damage );

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 지갑 · 깃발 · 가방 · 방 그래프를 비우고 저택을 새로 엽니다(판을 열 때 · 상태를 읽기 전). 저택이 거절하면 이유를 남기고 false 입니다. */
        [[nodiscard]] bool  initializeMansion();
        const GhostMansion& requireMansion() const { return _mansion.value( SW_FUNCTION_SIGNATURE ); }
        GhostMansion&       requireMansion() { return _mansion.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 판을 열 때 묶은 카탈로그입니다. 열기 전에 부르면 오류로 멈춥니다. */
        const GhostCatalog& requireCatalog() const
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( _pCatalog.get(), SW_FUNCTION_SIGNATURE );
        }
        /** @brief 방 @p roomID 에 들어가 그 방의 유령을 자리에 놓습니다. */
        void enterRoom( const hashed_string& roomID );
        /** @brief 걷고, 이어진 방으로 넘어가고, 잠긴 길이면 열쇠 문을 열어 봅니다. */
        void movePlayer( const float2& delta );
        /** @brief 손전등 · 스트로브 · 청소기 · 쓰기를 적용합니다. */
        void applyTools( const GhostHuntCommand& command, GameSeconds frameTime );
        /** @brief 청소기 — 기절한 유령을 빨아들이거나(줄다리기) 들킨 부를 깎습니다. */
        void applyVacuum( const GhostHuntCommand& command, GameSeconds frameTime );
        /** @brief 쓰기 — 서지 게이지가 찼으면 터뜨리고, 아니면 곁의 가구를 뒤지거나 작업대에서 청소기를 강화합니다. */
        void use();
        /** @brief 나타난 유령을 플레이어 쪽으로 다가오게 합니다. */
        void moveGhosts( float32 deltaTime );
        /** @brief 지금 방에서 잡히지 않은 첫 유령입니다. 판을 열기 전이거나 없으면 null 입니다. */
        const GhostInstance* findFirstGhost() const;
        /** @brief 이벤트를 피해 · 로그 · 결과로 옮깁니다. */
        void settle();

    private:
        PROPERTY( Required, Category = "Mansion", DisplayName = "Area Graph", Tooltip = "Rooms (rectangles in metres) and links; the kind of a locked link is the door id of the catalog" )
        AssetRef<AreaGraph> _areaGraph;
        PROPERTY( Required, Category = "Mansion", DisplayName = "Loot", Tooltip = "Loot tables of the furniture" )
        AssetRef<LootCatalog> _lootCatalog;
        PROPERTY( Category = "Mansion", DisplayName = "Start Room" )
        hashed_string _startRoom{};
        PROPERTY( Category = "Mansion", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 5 };
        PROPERTY( Category = "Mansion", DisplayName = "Bag Slots", Min = 1 )
        int32 _bagSlotCount{ 4 };
        PROPERTY( Category = "Player", DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 4.0f };
        PROPERTY( Category = "Player", DisplayName = "Max Health", Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Category = "Player", DisplayName = "Use Radius", Tooltip = "How near furniture the use command and the vacuum reach", Min = 0.1, Units = m )
        float32 _useRadius{ 2.0f };
        PROPERTY( Category = "Ghost", DisplayName = "Ghost Speed", Min = 0.0, Units = "m/s" )
        float32 _ghostSpeed{ 0.6f };
        PROPERTY( Category = "Ghost", DisplayName = "Ghost Reach", Tooltip = "An attack lands on a player nearer than this", Min = 0.0, Units = m )
        float32 _ghostReach{ 1.5f };
        PROPERTY( Category = "Ghost", DisplayName = "Ghost Spacing", Tooltip = "Distance between the ghosts of a room where they first hide", Min = 0.0, Units = m )
        float32 _ghostSpacing{ 1.5f };
        PROPERTY( Required, Category = "Sound", DisplayName = "GhostEventType Sounds", Tooltip = "Sound event per GhostEventType; an empty value is silent (every key must be written)" )
        EnumArray<GhostEventType, hashed_string> _arrGhostSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "GhostMansionEventType Sounds", Tooltip = "Sound event per GhostMansionEventType; an empty value is silent (every key must be written)" )
        EnumArray<GhostMansionEventType, hashed_string> _arrMansionSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Coins Sound" )
        hashed_string _coinsSound;

        BoundAssetRef<GhostCatalog> _pCatalog;
        BoundAssetRef<AreaGraph>    _pGraphAsset;
        BoundAssetRef<LootCatalog>  _pLoot;
        BoundAssetRef<ItemCatalog>  _pItemCatalog; ///< 가방 · 상자의 겹침 수(게임 범위의 아이템 카탈로그)
        PROPERTY( CustomState )
        AreaGraph _graph; ///< 방문 상태를 가진 이 판의 사본(저택이 빌린다)
        PROPERTY( CustomState )
        GameFlags _flags; ///< 한 판의 불 · 문(저택이 빌린다)
        PROPERTY( CustomState )
        optional<Inventory> _bag; ///< 한 판의 열쇠 가방(저택이 빌린다). 판을 열 때 만든다
        PROPERTY( CustomState )
        Wallet _wallet; ///< 한 판의 동전(저택이 빌린다)
        PROPERTY( CustomState )
        optional<GhostMansion> _mansion; ///< 판이 열렸을 때만 있다(위 넷을 빌린다)
        PROPERTY( RuntimeState )
        GhostHuntCommand _command{}; ///< 마지막 입력. 누름은 다음 걸음이 쓸 때까지 모이므로 키 틱에 남은 누름이 복원 뒤 다음 걸음에 쓰이게 싣는다
        PROPERTY( Transient )
        vector<GhostEvent> _listGhostEvent; ///< 걸음마다 비워 다시 쓰는 알림 그릇
        PROPERTY( Transient )
        vector<GhostMansionEvent> _listMansionEvent;
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _facing{ 0.0f, 1.0f };
        PROPERTY( RuntimeState, Min = 0.0, Watch = "GhostHunt.Health", Tooltip = "Player health" )
        float32 _health{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bStrobeHeld{ SW_FALSE }; ///< 앞 걸음에 스트로브를 모으고 있었다(뗀 걸음에 터진다)

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<GhostHuntGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
