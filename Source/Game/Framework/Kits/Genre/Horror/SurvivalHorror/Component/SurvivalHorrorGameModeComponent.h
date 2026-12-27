/**
 * @file SurvivalHorrorGameModeComponent.h
 * @brief 생존 공포 키트(`Game_SurvivalHorror`)의 디렉터 — 집 한 채를 빠져나가는 판을 진행합니다. 규칙은 키트의 세션(`SurvivalHorrorSession`)과 초자연 전투(`SurvivalHorrorEncounter`)이고,
 *        방은 방 그래프(`AreaGraph`)의 사각형, 쓸 수 있는 자리는 씬 데이터(`SurvivalHorrorMapLayout`)입니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트)을 들고 씬과 잇는다. 입력 읽기 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_SurvivalHorror`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          잠긴 길을 밀면 그 연결의 종류(`Link kind`)를 열쇠 자물쇠 id 로 열어 본다. 괴물 곁에서 쓰기를 누르면 전투가 열리고 차례가 데이터의 간격으로 흐르며, 그동안 걷지 못한다.
 *          목표 방에 들면 이기고 체력이나 정신력이 다하면 진다. 한 판의 깃발 · 가방 · 상자는 디렉터가 가지며 바탕 판에는 상금만 결과로 나간다. 자리는 모두 절대 자리다.
 *          시나리오: `dev/game/automation/survival_horror/survival_horror_slice.scenario.xml`.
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

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorEncounter.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorMapLayout.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorSession.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 플레이어가 한 걸음에 내는 명령입니다. 디렉터의 상태 칸(받아 둔 입력)으로 실린다. */
    REFLECT()
    struct SW_KIT_API SurvivalHorrorCommand
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _move{ 0.0f, 0.0f };
        PROPERTY()
        uint8 _bUseTriggered : 1; ///< 곁의 자리를 쓴다
        PROPERTY()
        uint8 _bLightTriggered : 1; ///< 손전등을 켜고 끈다
        PROPERTY()
        uint8                  _bHealTriggered : 1; ///< 섞을 수 있는 둘을 섞는다(없으면 가방의 회복 아이템을 쓴다)
        [[maybe_unused]] uint8 _reserved       : 5;

        SurvivalHorrorCommand()
            : _bUseTriggered{ SW_FALSE }
            , _bLightTriggered{ SW_FALSE }
            , _bHealTriggered{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @class SurvivalHorrorGameModeComponent
     * @brief 열쇠 · 단서 · 자물쇠 · 어둠 · 괴물을 지나 목표 방까지 가는 판을 입력 명령으로 진행합니다.
     */
    REFLECT( Category = "SurvivalHorror", DisplayName = "Survival Horror Game Mode",
             Tooltip = "Runs one survival horror house: rooms of the area graph, items, keys, clues, puzzles, darkness and turn based fights, until the goal room" )
    class SW_KIT_API SurvivalHorrorGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit SurvivalHorrorGameModeComponent( GameObject& owner );
        ~SurvivalHorrorGameModeComponent() override;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 다음 걸음이 씁니다(이동은 마지막 값, 누름은 걸음이 쓸 때까지 모은다).
         * @return 판이 진행 중이면 true 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( const SurvivalHorrorCommand& command );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 세션입니다. 판을 열기 전에 부르면 오류로 멈춥니다. */
        const SurvivalHorrorSession&   getSession() const { return requireSession(); }
        const SurvivalHorrorMapLayout& getStage() const { return _stage; }
        const AreaGraph&               getGraph() const { return _graph; }
        /** @brief 판이 열렸고 결과가 나지 않았으면 true 입니다. */
        bool isAcceptingInput() const override { return isMatchInProgress(); }
        /** @brief 전투 중이면 true 입니다. */
        FUNCTION( Watch = "SurvivalHorror.Fighting", Tooltip = "1 during a fight" )
        bool isFighting() const { return _encounterSpot >= 0; }
        /** @brief 이미 줍거나 쓰러뜨린 자리이면 true 입니다. */
        bool isSpotUsed( size_t spot ) const { return spot < _listUsedSpot.size() && _listUsedSpot[spot] == SW_TRUE; }
        /** @brief 플레이어의 절대 자리입니다. */
        AbsolutePosition getPlayerPosition() const { return AbsolutePosition::fromGround( _playerPosition ); }
        /** @brief 지금 지날 수 있는 연결이면 true 입니다(잠긴 문은 false). */
        bool isLinkOpen( const AreaLink& link ) const { return _graph.canTraverse( link._from, link._to, _flags ); }
        // 아래 읽기는 판을 연 뒤에만 부른다(열기 전이면 `requireSession` 이 멈춘다). 감시 값은 열기 전에 값이 없다.
        bool isInDarkness() const;
        FUNCTION( Watch = "SurvivalHorror.Dark", Tooltip = "1 while the player is in a dark room" )
        optional<bool> findInDarkness() const { return _session.transformWith( *this, &SurvivalHorrorGameModeComponent::isInDarkness ); }
        float32        getHealth() const { return requireSession().getHealth(); }
        FUNCTION( Watch = "SurvivalHorror.Health", Tooltip = "Health of the player" )
        optional<float32> findHealth() const { return _session.transform( &SurvivalHorrorSession::getHealth ); }
        float32           getHealthRatio() const;
        float32           getSanity() const { return requireSession().getSanity(); }
        FUNCTION( Watch = "SurvivalHorror.Sanity", Tooltip = "Sanity of the player" )
        optional<float32> findSanity() const { return _session.transformWith( *this, &SurvivalHorrorGameModeComponent::getSanity ); }
        float32           getSanityRatio() const { return requireSession().getSanityRatio(); }
        float32           getBattery() const { return requireSession().getBattery().getValue(); }
        FUNCTION( Watch = "SurvivalHorror.Battery", Tooltip = "Flashlight battery left" )
        optional<float32> findBattery() const { return _session.transformWith( *this, &SurvivalHorrorGameModeComponent::getBattery ); }
        FUNCTION( Watch = "SurvivalHorror.Hallucinating", Tooltip = "1 while the sanity is low enough to hallucinate" )
        optional<bool> findHallucinating() const { return _session.transform( &SurvivalHorrorSession::isHallucinating ); }
        float32        getBatteryRatio() const { return requireSession().getBattery().getRatio(); }
        bool           isFlashlightOn() const { return requireSession().isFlashlightOn(); }
        FUNCTION( Watch = "SurvivalHorror.Flashlight", Tooltip = "1 while the flashlight is on" )
        optional<bool> findFlashlightOn() const { return _session.transform( &SurvivalHorrorSession::isFlashlightOn ); }
        FUNCTION( Watch = "SurvivalHorror.BagRows", Tooltip = "Rows of the bag grid" )
        int32 getBagRows() const { return _bag.getHeight(); }
        FUNCTION( Watch = "SurvivalHorror.Items", Tooltip = "Stacks in the bag" )
        int32 getItemCount() const { return static_cast<int32>( _bag.getItems().size() ); }
        FUNCTION( Watch = "SurvivalHorror.HasItem", Tooltip = "How many of the item (key) the bag holds" )
        int32 getHeldCount( const hashed_string& itemID ) const { return _bag.getItemCount( itemID ); }
        /** @brief 아이템 상자에서 물건이 든 칸 수입니다. */
        FUNCTION( Watch = "SurvivalHorror.BoxItems", Tooltip = "Filled slots of the item box" )
        int32 countBoxItems() const;
        /** @brief 아직 쓰러뜨리지 않은 괴물 수입니다. */
        FUNCTION( Watch = "SurvivalHorror.Monsters", Tooltip = "Monsters left" )
        int32 countMonsters() const;
        FUNCTION( Watch = "SurvivalHorror.PlayerX", Tooltip = "Absolute X of the player (m)" )
        float32 getPlayerX() const { return _playerPosition._x; }
        FUNCTION( Watch = "SurvivalHorror.PlayerZ", Tooltip = "Absolute Z of the player (m)" )
        float32 getPlayerZ() const { return _playerPosition._y; }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "survivalhorror.hurt", Tooltip = "Take health and sanity from the player" ) bool hurtPlayer( float32 health, float32 sanity );

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 깃발 · 가방 · 상자 · 방 그래프를 비우고 세션을 새로 엽니다(판을 열 때 · 상태를 읽기 전). 세션이 거절하면 이유를 남기고 false 입니다. */
        [[nodiscard]] bool           initializeSession();
        const SurvivalHorrorSession& requireSession() const { return _session.value( SW_FUNCTION_SIGNATURE ); }
        SurvivalHorrorSession&       requireSession() { return _session.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 걷고, 이어진 방으로 넘어가고, 잠긴 길이면 열쇠로 열어 봅니다. */
        void movePlayer( const float2& delta );
        /** @brief 지금 방의 괴물들을 목격합니다(정신력이 깎인다). */
        void witnessMonsters();
        /** @brief 곁의 가장 가까운 자리를 씁니다. */
        void use();
        /** @brief 자리 하나를 씁니다. */
        void useSpot( size_t spotIndex );
        /** @brief 가방의 물건(열쇠 빼고)을 모두 상자에 넣고, 넣을 것이 없으면 상자의 물건을 가방에 들어가는 만큼 모두 꺼냅니다. */
        void useItemBox();
        /** @brief 추리 — 가진 단서의 필요한 연결을 보드에 잇고 답을 냅니다. */
        void submitDeduction( const SurvivalHorrorInteractionPoint& spot );
        /** @brief 섞을 수 있는 둘을 섞거나, 없으면 회복 아이템을 씁니다. */
        void heal();
        /** @brief 괴물 자리 @p spotIndex 와 싸움을 엽니다. 탄약이 있으면 한 발을 써 힘 주사위를 더합니다. */
        void startEncounter( size_t spotIndex );
        /** @brief 전투를 데이터의 간격으로 한 차례씩 진행합니다. */
        void updateEncounter( GameSeconds frameTime );
        /** @brief 이 전투의 조사자입니다(씬 데이터 + 탄약 보너스). */
        vector<SurvivalHorrorInvestigator> makeInvestigators() const;
        /** @brief 이벤트를 로그로 내고 결과를 정합니다. */
        void settle();

    private:
        PROPERTY( Required, Category = "House", DisplayName = "Area Graph", Tooltip = "Rooms (rectangles in metres) and links; the kind of a locked link is the key lock id of the catalog" )
        AssetRef<AreaGraph> _areaGraph;
        PROPERTY( Category = "House", DisplayName = "Stage" )
        SurvivalHorrorMapLayout _stage{};
        PROPERTY( Category = "House", DisplayName = "Item Box Slots", Min = 1 )
        int32 _boxSlotCount{ 8 };
        PROPERTY( Category = "House", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 3 };
        PROPERTY( Category = "Player", DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 4.0f };
        PROPERTY( Category = "Player", DisplayName = "Use Radius", Min = 0.1, Units = m )
        float32 _useRadius{ 1.5f };
        PROPERTY( Category = "Fight", DisplayName = "Investigator", Tooltip = "Dice and points the player fights with" )
        SurvivalHorrorInvestigator _investigator{};
        PROPERTY( Category = "Fight", DisplayName = "Ammo Item", Tooltip = "Item one shot of which a fight spends (empty: no gun)" )
        CatalogKey<ItemDef> _ammoItem{};
        PROPERTY( Category = "Fight", DisplayName = "Ammo Strength", Tooltip = "Combat dice one shot adds", Min = 0 )
        int32 _ammoStrength{ 0 };
        PROPERTY( Category = "Fight", DisplayName = "Damage Per Point", Tooltip = "Health or sanity one lost point of the fight costs", Min = 0.0 )
        float32 _damagePerPoint{ 10.0f };
        PROPERTY( Category = "Fight", DisplayName = "Turn Interval", Min = 0.01, Units = s )
        Duration _turnDuration{ Duration::fromSeconds( 0.5 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "SurvivalHorrorEventKind Sounds", Tooltip = "Sound event per SurvivalHorrorEventKind; an empty value is silent (every key must be written)" )
        EnumArray<SurvivalHorrorEventKind, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Flashlight Sound" )
        hashed_string _flashlightSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Pickup Sound" )
        hashed_string _pickupSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Heal Sound" )
        hashed_string _healSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Fight Sound" )
        hashed_string _fightSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Shot Sound" )
        hashed_string _shotSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound;

        BoundAssetRef<SurvivalHorrorCatalog> _pCatalog;
        BoundAssetRef<AreaGraph>             _pGraphAsset;
        BoundAssetRef<ItemCatalog>           _pItemCatalog; ///< 가방 · 상자의 겹침 수(게임 범위의 아이템 카탈로그)
        // 아래 여섯은 손 본문이 `initializeSession`(전투는 같은 괴물로 `initialize`)으로 다시 연 뒤에 읽는다. 반사 칸은 그보다 먼저 읽혀 다시 열기가 지운다.
        PROPERTY( CustomState )
        AreaGraph _graph; ///< 방문 상태를 가진 이 판의 사본(세션이 빌린다)
        PROPERTY( CustomState )
        GameFlags _flags; ///< 한 판의 문 · 퍼즐(세션이 빌린다)
        PROPERTY( CustomState )
        GridInventory _bag; ///< 한 판의 격자 가방(세션이 빌린다)
        PROPERTY( CustomState )
        optional<Inventory> _itemBox; ///< 한 판의 아이템 상자(세션이 빌린다). 판을 열 때 만든다
        PROPERTY( CustomState )
        optional<SurvivalHorrorSession> _session; ///< 판이 열렸을 때만 있다(위 다섯을 빌린다)
        PROPERTY( CustomState )
        SurvivalHorrorEncounter _encounter; ///< `_encounterSpot` 이 있을 때만 뜻이 있다
        PROPERTY( RuntimeState )
        SurvivalHorrorCommand _command{}; ///< 마지막 입력. 누름은 다음 걸음이 쓸 때까지 모이므로 키 틱에 남은 누름이 복원 뒤 다음 걸음에 쓰이게 싣는다
        PROPERTY( Transient )
        vector<SurvivalHorrorEvent> _listEvent; ///< 걸음마다 비워 다시 쓰는 알림 그릇
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState, Min = -1 )
        int32 _encounterSpot{ constant::invalid_index::kInt32 }; ///< 싸우는 괴물 자리(-1 이면 싸우지 않는다)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bArmed{ SW_FALSE }; ///< 이 전투에 탄약을 썼다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _aimStrength{ 0 }; ///< 이 전투에서 탄약이 더한 힘 주사위. 정신력이 낮을수록 조준이 흔들려 줄고(`SurvivalHorrorSession::computeAimSwayScale`), 전투 중 정신력이 변하므로 연 때의 값을 싣는다
        PROPERTY( RuntimeState )
        vector<uint8> _listUsedSpot{}; ///< 자리마다 줍거나 쓰러뜨렸는지(씬 데이터 순서, 0 · 1). 수와 값은 손 본문이 본다
        PROPERTY( RuntimeState )
        Countdown _turn{};

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<SurvivalHorrorGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
