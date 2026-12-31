#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureShadowWorld.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AdventureViewComponent
     * @brief `Move` 축 · 쓰기 · 요리 액션을 프레임마다 디렉터 입력 명령으로 넘기고 판을 그립니다.
     */
    REFLECT( Category = "ActionAdventure", DisplayName = "Adventure Avatar",
             Tooltip = "Client side of an action adventure: sends input commands to the Adventure Game Mode on the same object and draws its regions, beacons, camps and player" )
    class AdventureViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit AdventureViewComponent( GameObject& owner );
        ~AdventureViewComponent() override;

        /** @brief 이번 프레임에 그린 겹세계 표시의 수입니다 — `wall:<지금 겹의 벽> portal:<틈> lamp:<등불>`. */
        FUNCTION( Watch = "Adventure.ShownLayer", Tooltip = "Layered world marks drawn this frame: walls of the current layer, light portals, shadow lamps" )
        string getShownLayerText() const;
        FUNCTION( Watch = "Adventure.ShownTrail", Tooltip = "Trail marks drawn this frame while the transformed player senses" )
        int32 getShownTrailMarkCount() const { return _shownTrailMarkCount; }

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
        PROPERTY( NoSave )
        int32 _shownTrailMarkCount{ 0 };
    };

    AdventureViewComponent::AdventureViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&AdventureViewComponent::updateAvatar, &AdventureViewComponent::submitInput>() )
        , _cubeViews{ *this }
        , _sphereViews{ *this }
        , _transformedViews{ *this }
        , _burningRevision{}
        , _listBurningCell{}
        , _listUpdraftCell{}
    {
    }

    AdventureViewComponent::~AdventureViewComponent() = default;

    string AdventureViewComponent::getShownLayerText() const
    {
        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "wall:%# portal:%# lamp:%#", _shownWallCount, _shownPortalCount, _shownLampCount );
        return text.toString();
    }

    void AdventureViewComponent::destroyViews( GameObjectManager& /*manager*/ )
    {
        _burningRevision.reset();
        _listBurningCell.clear();
        _listUpdraftCell.clear();
        _shownWallCount      = 0;
        _shownPortalCount    = 0;
        _shownLampCount      = 0;
        _shownTrailMarkCount = 0;
    }

    void AdventureViewComponent::updateAvatar( GameObjectManager& manager, AdventureGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &AdventureViewComponent::showWorld, director, manager );
    }

    void AdventureViewComponent::submitInput( const GameModeInput& input, AdventureGameModeComponent& director )
    {
        const AdventureGameModeComponent::PlayerCommand command{ input.getVector2D( _moveAction ), input.wasActionTriggered( _useAction ), input.wasActionTriggered( _cookAction ),
                                                                 input.wasActionTriggered( _torchAction ),
                                                                 input.wasActionTriggered( _powerNextAction ), input.wasActionTriggered( _powerUseAction ), input.wasActionTriggered( _stowAction ),
                                                                 input.wasActionTriggered( _orbRewardAction ), input.wasActionTriggered( _sprintAction ), input.isActionDown( _useAction ) };
        (void)director.submitPlayerInput( command ); // 열린 판인지는 위에서 보았다
    }

    void AdventureViewComponent::showWorld( const AdventureGameModeComponent& director, GameObjectManager& manager )
    {
        const AdventureRegionCatalog* const pRegions = director.findRegions();
        const GameStateComponent* const     pState   = GameStateComponent::findOnOwner( director );
        if ( pRegions == nullptr || pState == nullptr )
            return;
        const bool bShadow = director.getShadowWorld().isShadow();
        for ( const AdventureRegionDef& region : pRegions->getAll() )
        {
            showBorder( region, bShadow ? _shadowColor : _borderColor, manager );
            if ( bShadow )
                (void)showBlock( region._min, region._max, kShadowGroundTop, _shadowColor, manager );
            if ( region._beacon.isSet() )
            {
                const bool             bLit = region.isBeaconLit( pState->getFlags() );
                const AbsolutePosition center{ float3( region._beacon._position._x, _beaconSize._y * 0.5f, region._beacon._position._y ) };
                (void)_cubeViews.show( manager, _cubePrefab, center, _beaconSize, 0.0f, bLit ? _litBeaconColor : _unlitBeaconColor );
            }
            if ( region._camp.isSet() )
            {
                const AbsolutePosition center{ float3( region._camp._position._x, _campHeight, region._camp._position._y ) };
                (void)_sphereViews.show( manager, _spherePrefab, center, float3{ _campRadius * 2.0f }, 0.0f, _campColor );
            }
        }
        showElements( director, manager );
        const float32 cellSize = director.getElementCellSize();
        for ( const AdventureRegionDef& region : pRegions->getAll() )
        {
            for ( const AdventureCellDef& cell : region._listCell )
            {
                const SRGBColor& color = cell._material == AdventureMaterial::Water ? _borderColor : _propColor;
                const float3     size{ cellSize, _borderWidth * 2.0f, cellSize };
                (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( cell._position, _borderWidth ), size, 0.0f, color );
            }
        }
        showRelicState( director, *pRegions, *pState, manager );
        showShadowWorld( director, manager );
        showPlayer( director, manager );
    }

    void AdventureViewComponent::showPlayer( const AdventureGameModeComponent& director, GameObjectManager& manager )
    {
        const float2& position   = director.getPlayerPosition();
        const float32 altitude   = director.getRelicState().getAltitude();
        const float32 bodyHeight = _playerHeight + altitude;
        if ( director.getShadowWorld().isTransformed() && _transformedPrefab.empty() == false )
        {
            const float2 facing{ static_cast<float32>( FacingDirectionInfo::getStepX( director.getFacing() ) ), static_cast<float32>( FacingDirectionInfo::getStepY( director.getFacing() ) ) };
            const float2 move = director.getCommandMove();
            // 걷는 동안은 걷는 쪽을, 서 있으면 마지막으로 본 좌우를 본다(`_facing` 은 x 축 걸음만 돌린다)
            const float2      heading = move.getLength() > FacingDirectionInfo::kAxisDeadZone ? move : facing;
            const float32     yaw     = OrientationUtil::computeYaw( float3::fromHorizontal( heading ) );
            GameObject* const pBody   = _transformedViews.showBody( manager, _transformedPrefab, AbsolutePosition::fromGround( position, altitude ), yaw );
            if ( pBody != nullptr )
            {
                if ( SkeletalAnimatorComponent* const pAnimator = pBody->getComponent<SkeletalAnimatorComponent>() )
                    (void)pAnimator->getParameters().setNumberByName( _transformedSpeedParameter, move.getLength() );
            }
        }
        else
        {
            (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( position, bodyHeight ), float3{ _playerRadius * 2.0f }, 0.0f, _playerColor );
        }
        if ( director.getRelicState().isSparking() )
            (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( position, bodyHeight + _playerRadius * 2.0f ), float3{ _playerRadius }, 0.0f, _burnColor );
    }

    void AdventureViewComponent::showElements( const AdventureGameModeComponent& director, GameObjectManager& manager )
    {
        const AdventureElementGrid* const pElements = director.findElements();
        if ( pElements == nullptr )
            return;
        const float2& grassMin = director.getGrassMin();
        const float2& grassMax = director.getGrassMax();
        const float2  center   = ( grassMin + grassMax ) * 0.5f;
        const float2  extent   = grassMax - grassMin;
        (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( center, _borderWidth ), float3{ extent._x, _borderWidth, extent._y }, 0.0f, _grassColor );
        // 타는 칸 목록은 격자가 바뀔 때만 다시 모은다. show 는 프레임마다 부른다(색 걸기 계약: MaterialTintCache::apply).
        if ( _burningRevision != pElements->getRevision() )
        {
            _listBurningCell.clear();
            for ( int32 cellY = 0; cellY < pElements->getHeight(); ++cellY )
            {
                for ( int32 cellX = 0; cellX < pElements->getWidth(); ++cellX )
                {
                    if ( pElements->isBurning( int2{ cellX, cellY } ) )
                        _listBurningCell.push_back( int2{ cellX, cellY } );
                }
            }
            _listUpdraftCell.clear();
            pElements->collectUpdraft( _listUpdraftCell );
            _burningRevision = pElements->getRevision();
        }
        const float32 cellSize   = director.getElementCellSize();
        const float32 side       = cellSize * _burnFill;
        const auto    findCenter = [&grassMin, cellSize]( const int2& cell )
        {
            return float2{ grassMin._x + ( static_cast<float32>( cell._x ) + 0.5f ) * cellSize, grassMin._y + ( static_cast<float32>( cell._y ) + 0.5f ) * cellSize };
        };
        for ( const int2& cell : _listBurningCell )
        {
            (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( findCenter( cell ), _burnHeight * 0.5f ), float3{ side, _burnHeight, side }, 0.0f, _burnColor );
        }
        const float32 updraftHeight = director.getRelicRules()._updraftHeight;
        for ( const int2& cell : _listUpdraftCell )
        {
            const float3 column{ kUpdraftWidth, updraftHeight, kUpdraftWidth };
            (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( findCenter( cell ), updraftHeight * 0.5f ), column, 0.0f, _borderColor );
        }
    }

    void AdventureViewComponent::showRelicState( const AdventureGameModeComponent& director, const AdventureRegionCatalog& regions, const GameStateComponent& state,
                                                 GameObjectManager& manager )
    {
        const AdventureRelicState& relicState = director.getRelicState();
        for ( const AdventurePropState& prop : relicState.getProps() )
        {
            const bool    bCeiling = prop._type == AdventurePropType::Ceiling;
            const float32 height   = bCeiling ? director.getRelicRules()._ascendHeight : kPropHeight;
            const float3  size     = bCeiling ? float3{ kCeilingWidth, kCeilingThickness, kCeilingWidth } : float3{ kPropSize };
            (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( prop._position, height ), size, 0.0f, _propColor );
        }
        if ( const float2* const pBomb = relicState.findBomb() )
            (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( *pBomb, kBombHeight ), float3{ kBombSize }, 0.0f, _burnColor );
        for ( const AdventureRegionDef& region : regions.getAll() )
        {
            for ( const AdventureBarrierDef& barrier : region._listBarrier )
            {
                if ( state.getFlags().hasFlag( barrier._flag ) )
                    continue;
                (void)showBlock( barrier._min, barrier._max, kBarrierHeight, _grassColor, manager );
            }
            for ( const AdventurePuzzleDef& plate : region._listPlate )
            {
                if ( state.getFlags().hasFlag( plate._flag ) )
                    continue;
                const float3 size{ plate._radius, kPlateThickness, plate._radius };
                (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( plate._position, kPlateHeight ), size, 0.0f, _plateColor );
                if ( plate._type == AdventurePuzzleType::Race )
                    (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( plate._end, kPlateHeight ), size, 0.0f, _plateColor );
            }
        }
        // 던전의 장치는 쓸 자리를 상자로 보인다(풀린 뒤에도 그 자리에 있다).
        if ( const AdventureDungeonCatalog* const pDungeonCatalog = director.findDungeonCatalog() )
        {
            for ( const AdventureDungeonDef& dungeon : pDungeonCatalog->getAll() )
            {
                for ( const AdventureDevicePlacement& device : dungeon._listDevice )
                {
                    (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( device._position, kPropHeight ), float3{ kPropSize }, 0.0f, _plateColor );
                }
            }
        }
        for ( int32 villagerIndex = 0; villagerIndex < director.getVillagerCount(); ++villagerIndex )
        {
            (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( director.computeVillagerPosition( villagerIndex ), kNPCHeight ), float3{ kNPCSize }, 0.0f, _npcColor );
        }
    }

    void AdventureViewComponent::showShadowWorld( const AdventureGameModeComponent& director, GameObjectManager& manager )
    {
        const AdventureShadowWorldRules& rules = director.getShadowRules();
        const AdventureShadowWorld&      world = director.getShadowWorld();
        _shownWallCount                        = 0;
        _shownPortalCount                      = 0;
        _shownLampCount                        = 0;
        _shownTrailMarkCount                   = 0;
        for ( const AdventureLayerWallDef& wall : rules._listWall )
        {
            if ( wall._layer == world.getLayer() && showBlock( wall._min, wall._max, kBarrierHeight, _layerWallColor, manager ) )
                ++_shownWallCount;
        }
        if ( world.isShadow() )
        {
            for ( const float2& lamp : rules._listLamp )
            {
                if ( showZone( lamp, rules._lampRadius, _litBeaconColor, manager ) )
                    ++_shownLampCount;
            }
            for ( const AdventureShadowFragmentDef& fragment : rules._listFragment )
            {
                if ( world.hasFragment( fragment._id ) )
                    continue;
                (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( fragment._at, kFragmentHeight ), float3{ kFragmentSize }, 0.0f, _fragmentColor );
                if ( director.isSenseActive() == false )
                    continue;
                for ( const float2& mark : fragment._listTrail )
                {
                    if ( _sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( mark, kTrailMarkHeight ), float3{ kTrailMarkSize }, 0.0f, _trailColor ) )
                        ++_shownTrailMarkCount;
                }
            }
            return;
        }
        for ( const float2& portal : rules._listPortal )
        {
            if ( showZone( portal, rules._portalRadius, _portalColor, manager ) )
                ++_shownPortalCount;
        }
        if ( world.hasReturnPortal() && showZone( world.getReturnPortal(), rules._portalRadius, _portalColor, manager ) )
            ++_shownPortalCount;
    }

    bool AdventureViewComponent::showBlock( const float2& min, const float2& max, float32 height, const SRGBColor& color, GameObjectManager& manager )
    {
        const float2 center = ( min + max ) * 0.5f;
        const float2 extent = max - min;
        return _cubeViews.show( manager, _cubePrefab, AbsolutePosition::fromGround( center, height * 0.5f ), float3{ extent._x, height, extent._y }, 0.0f, color );
    }

    bool AdventureViewComponent::showZone( const float2& center, float32 radius, const SRGBColor& color, GameObjectManager& manager )
    {
        // 가운데를 어둠 땅의 윗면에 둔다 — 더 낮으면 가장자리가 땅에 묻혀 실제보다 좁아 보인다
        return _sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( center, kShadowGroundTop ), float3{ radius * 2.0f, kZoneThickness, radius * 2.0f }, 0.0f, color );
    }

    void AdventureViewComponent::showBorder( const AdventureRegionDef& region, const SRGBColor& color, GameObjectManager& manager )
    {
        const float32 half    = _borderWidth * 0.5f; // 땅 위에 앉힌다
        const float32 centerX = ( region._min._x + region._max._x ) * 0.5f;
        const float32 centerZ = ( region._min._y + region._max._y ) * 0.5f;
        const float3  alongX( region._max._x - region._min._x, _borderWidth, _borderWidth );
        const float3  alongZ( _borderWidth, _borderWidth, region._max._y - region._min._y );
        (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( centerX, half, region._min._y ) }, alongX, 0.0f, color );
        (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( centerX, half, region._max._y ) }, alongX, 0.0f, color );
        (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( region._min._x, half, centerZ ) }, alongZ, 0.0f, color );
        (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( region._max._x, half, centerZ ) }, alongZ, 0.0f, color );
    }
} // namespace sw

#include "AdventureViewComponent.cpp.gen.inl"
