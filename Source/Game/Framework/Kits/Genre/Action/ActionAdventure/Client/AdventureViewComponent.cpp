#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Client/AdventureViewComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureShadowWorld.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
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
