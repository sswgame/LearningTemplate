/**
 * @file AdventureViewComponent.h
 * @brief 액션 어드벤처의 클라이언트 몫 — 입력을 디렉터 명령으로 넘기고 지역 · 봉화 · 야영지 · 겹세계 · 플레이어를 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AdventureGameModeComponent;
    class AdventureRegionCatalog;
    struct AdventureRegionDef;
    class GameStateComponent;

    /**
     * @class AdventureViewComponent
     * @brief `Move` 축 · 쓰기 · 요리 액션을 프레임마다 디렉터 입력 명령으로 넘기고 판을 그립니다.
     */
    REFLECT( Category = "ActionAdventure", DisplayName = "Adventure Avatar",
             Tooltip = "Client side of an action adventure: sends input commands to the Adventure Game Mode on the same object and draws its regions, beacons, camps and player" )
    class SW_KIT_CLIENT_API AdventureViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit AdventureViewComponent( GameObject& owner );
        ~AdventureViewComponent() override;

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        // 유물 물체 · 발판 · 주민의 그림 크기 · 높이(m). 판정과 무관한 임시 상자 그림이다.
        static constexpr float32 kPropSize         = 0.8f;
        static constexpr float32 kPropHeight       = 0.4f;
        static constexpr float32 kCeilingWidth     = 1.5f;
        static constexpr float32 kCeilingThickness = 0.2f;
        static constexpr float32 kBarrierHeight    = 0.8f;
        static constexpr float32 kBombSize         = 0.5f;
        static constexpr float32 kBombHeight       = 0.25f;
        static constexpr float32 kPlateThickness   = 0.1f;
        static constexpr float32 kPlateHeight      = 0.05f;
        static constexpr float32 kNPCSize          = 0.6f;
        static constexpr float32 kNPCHeight        = 0.6f;
        static constexpr float32 kUpdraftWidth     = 0.08f; ///< 상승 기류를 보이는 기둥의 굵기
        static constexpr float32 kShadowGroundTop  = 0.04f; ///< 어둠 겹의 땅 판 윗면 높이. 발판(0.1)보다 낮다
        static constexpr float32 kZoneThickness    = 0.2f;  ///< 틈 · 등불이 듣는 자리를 보이는 납작한 구의 두께
        static constexpr float32 kFragmentSize     = 0.5f;
        static constexpr float32 kFragmentHeight   = 0.6f;
        static constexpr float32 kTrailMarkSize    = 0.25f;
        static constexpr float32 kTrailMarkHeight  = 0.2f;

        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 그립니다. */
        void updateAvatar( GameObjectManager& manager, AdventureGameModeComponent& director );
        void submitInput( const GameModeInput& input, AdventureGameModeComponent& director );
        /** @brief 판을 보입니다. 지역 표 · 플레이어 자리는 절대 자리다. */
        void showWorld( const AdventureGameModeComponent& director, GameObjectManager& manager );
        /** @brief 풀밭을 한 장의 판으로, 타는 칸을 상자로 보입니다(금속 · 물 칸은 `showWorld` 가 지역 표로 보인다). */
        void showElements( const AdventureGameModeComponent& director, GameObjectManager& manager );
        /** @brief 유물 능력의 물체 · 폭탄 · 안 풀린 발판 · 주민을 보입니다. */
        void showRelicState( const AdventureGameModeComponent& director, const AdventureRegionCatalog& regions, const GameStateComponent& state, GameObjectManager& manager );
        /** @brief 지금 겹에만 선 벽과, 빛 세계면 틈 · 돌아갈 틈, 어둠이면 등불이 지키는 자리 · 남은 조각(감각을 켜면 냄새 자국)을 보입니다. */
        void showShadowWorld( const AdventureGameModeComponent& director, GameObjectManager& manager );
        /** @brief 플레이어 몸을 그립니다 — 변한 모습이고 `_transformedPrefab` 이 있으면 그 몸, 아니면 구입니다. */
        void showPlayer( const AdventureGameModeComponent& director, GameObjectManager& manager );
        /** @brief 평면 사각 @p min ~ @p max 위에 높이 @p height 의 상자를 앉힙니다. 그렸으면 true 입니다. */
        bool showBlock( const float2& min, const float2& max, float32 height, const SRGBColor& color, GameObjectManager& manager );
        /** @brief 반지름 @p radius 의 자리를 납작한 구로 보입니다. 그렸으면 true 입니다. */
        bool showZone( const float2& center, float32 radius, const SRGBColor& color, GameObjectManager& manager );
        /** @brief 지역 경계 넷을 얇은 상자로 보입니다 — 씬에 땅 메시가 없는 지역(확장 팩)도 어디까지 걸을 수 있는지 보인다. */
        void showBorder( const AdventureRegionDef& region, const SRGBColor& color, GameObjectManager& manager );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the player (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action that lights a beacon or rests at a camp (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cook Action", Tooltip = "InputMap action that cooks the bag's ingredients at a camp and eats the dish (required)" )
        hashed_string _cookAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Torch Action", Tooltip = "InputMap action that lights the grass cell the player faces (required)" )
        hashed_string _torchAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Power Next Action", Tooltip = "InputMap action that selects the next relic power (required)" )
        hashed_string _powerNextAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Power Use Action", Tooltip = "InputMap action that uses the selected relic power (required)" )
        hashed_string _powerUseAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Stow Action", Tooltip = "InputMap action that puts the gear away or draws it (required)" )
        hashed_string _stowAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Sprint Action", Tooltip = "InputMap Down action that sprints while held (required)" )
        hashed_string _sprintAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Orb Reward Action", Tooltip = "InputMap action that switches the vessel shrine orbs are exchanged for (required)" )
        hashed_string _orbRewardAction{};
        PROPERTY( Category = "View", DisplayName = "Cube Prefab", Required, Tooltip = "1 m cube stretched into region borders and beacons" )
        AssetRef<PrefabAsset> _cubePrefab{};
        PROPERTY( Category = "View", DisplayName = "Sphere Prefab", Required, Tooltip = "1 m diameter sphere scaled to camps and the player" )
        AssetRef<PrefabAsset> _spherePrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Border Color" )
        SRGBColor _borderColor{};
        PROPERTY( Category = "View", DisplayName = "Border Width", Min = 0.01, Units = m )
        float32 _borderWidth{ 0.1f };
        PROPERTY( Category = "View", DisplayName = "Beacon Size", Tooltip = "Full size of a beacon box; it stands on the floor", Units = m, Meta = "Shape=None" )
        float3 _beaconSize{ 0.6f, 2.0f, 0.6f };
        PROPERTY( Required, Category = "View", DisplayName = "Lit Beacon Color" )
        SRGBColor _litBeaconColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Unlit Beacon Color" )
        SRGBColor _unlitBeaconColor{};
        PROPERTY( Category = "View", DisplayName = "Camp Radius", Min = 0.01, Units = m, Meta = "Shape=None" )
        float32 _campRadius{ 0.4f };
        PROPERTY( Category = "View", DisplayName = "Camp Height", Tooltip = "Height of a camp's center above the floor", Units = m )
        float32 _campHeight{ 0.2f };
        PROPERTY( Required, Category = "View", DisplayName = "Camp Color" )
        SRGBColor _campColor{};
        PROPERTY( Category = "View", DisplayName = "Player Radius", Min = 0.01, Units = m, Meta = "Shape=None" )
        float32 _playerRadius{ 0.28f };
        PROPERTY( Category = "View", DisplayName = "Player Height", Tooltip = "Height of the player's center above the floor", Units = m )
        float32 _playerHeight{ 0.5f };
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Prop Color", Tooltip = "Boxes of relic props" )
        SRGBColor _propColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Plate Color", Tooltip = "Flat slab of an unsolved weight plate" )
        SRGBColor _plateColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Villager Color" )
        SRGBColor _npcColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Grass Color", Tooltip = "Slab over the whole grass patch" )
        SRGBColor _grassColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Burn Color", Tooltip = "Box over each burning grass cell" )
        SRGBColor _burnColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Shadow Color", Tooltip = "Ground and borders of every region while the player is in the shadow world" )
        SRGBColor _shadowColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Layer Wall Color", Tooltip = "Walls that stand only in the current layer" )
        SRGBColor _layerWallColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Portal Color", Tooltip = "Area around a light world portal where the mirror works" )
        SRGBColor _portalColor{};
        PROPERTY( Category = "View", DisplayName = "Fragment Color", Tooltip = "Uncollected fragment in the shadow world" )
        SRGBColor _fragmentColor{ 1.0f, 0.85f, 0.35f, 1.0f };
        PROPERTY( Category = "View", DisplayName = "Trail Color", Tooltip = "Trail marks the transformed player senses" )
        SRGBColor _trailColor{ 0.95f, 0.45f, 0.2f, 1.0f };
        PROPERTY( Category = "View", DisplayName = "Transformed Prefab", Tooltip = "Body shown while the player is transformed in the shadow world; empty keeps the sphere" )
        AssetRef<PrefabAsset> _transformedPrefab{};
        PROPERTY( DefaultName, Category = "View", DisplayName = "Transformed Speed Parameter", Tooltip = "Animator parameter of the transformed body that takes the walk input length (0-1)" )
        hashed_string _transformedSpeedParameter{ "Speed" };
        PROPERTY( Category = "View", DisplayName = "Burn Height", Min = 0.01, Units = m )
        float32 _burnHeight{ 0.6f };
        PROPERTY( Category = "View", DisplayName = "Burn Fill", Tooltip = "Share of a cell's side the burning box covers", Min = 0.1, Max = 1.0 )
        float32 _burnFill{ 0.8f };

        PROPERTY( NoSave )
        PrefabViewPool _cubeViews;
        PROPERTY( NoSave )
        PrefabViewPool _sphereViews;
        PROPERTY( NoSave )
        PrefabViewPool _transformedViews;
        PROPERTY( NoSave )
        IdentityToken _burningRevision; ///< `_listBurningCell` 를 모은 때의 `AdventureElementGrid::getRevision` — 같으면 격자를 다시 훑지 않는다
        PROPERTY( NoSave )
        vector<int2> _listBurningCell;
        PROPERTY( NoSave )
        vector<int2> _listUpdraftCell; ///< 상승 기류가 있는 칸(`_burningRevision` 과 함께 모은다)
        PROPERTY( NoSave )
        int32 _shownWallCount{ 0 };
        PROPERTY( NoSave )
        int32 _shownPortalCount{ 0 };
        PROPERTY( NoSave )
        int32 _shownLampCount{ 0 };
        PROPERTY( NoSave, ReadOnly, Watch = "Adventure.ShownTrail", Tooltip = "Trail marks drawn this frame while the transformed player senses" )
        int32 _shownTrailMarkCount{ 0 };
    };
} // namespace sw
