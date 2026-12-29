#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/Component/GhostHuntGameModeComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

namespace sw
{
    namespace
    {
        struct GhostHuntGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "GHGM" };
            static constexpr float32         kFurnitureSpacing = 2.0f;  ///< 안쪽 벽을 따라 놓은 가구 사이(m)
            static constexpr float32         kFurnitureWallGap = 1.0f;  ///< 안쪽 벽에서 가구까지(m)
            static constexpr float32         kGhostDepthRatio  = 0.25f; ///< 유령이 처음 숨는 자리 — 방 가운데에서 방 깊이의 이 비율만큼 안쪽
            static constexpr float32         kGhostWallGap     = 0.5f;  ///< 유령은 방의 벽에서 이만큼 안쪽에만 있다(m)

            /** @brief 카탈로그에 유령 · 불이 정해진 방이면 true 입니다(복도는 그래프에만 있다). */
            static bool isHaunted( const GhostCatalog& catalog, const AreaDef& area ) { return catalog.findRoom( area._id ) != nullptr; }
        };
    } // namespace

    GhostHuntGameModeComponent::GhostHuntGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pGraphAsset{}
        , _pLoot{}
        , _pItemCatalog{}
        , _graph{}
        , _flags{}
        , _bag{}
        , _wallet{}
        , _mansion{}
        , _listGhostEvent{}
        , _listMansionEvent{}
    {
        constexpr uint32 kKitDefaultSeed = 5; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    GhostHuntGameModeComponent::~GhostHuntGameModeComponent() = default;

    bool GhostHuntGameModeComponent::initializeMansion()
    {
        _mansion.reset();
        _graph = *_pGraphAsset;
        _graph.resetState();
        _flags.clear();
        _wallet.clear();
        _bag.emplace( *_pItemCatalog, _bagSlotCount ); // 저택은 위에서 비워 빌린 주소가 없다. 슬롯 수의 범위는 `PROPERTY( Min )` 가 거른다
        optional<GhostMansion> made = GhostMansion::make( *_pCatalog, *_pLoot, _graph, _flags, *_bag, _wallet, getSeed() );
        if ( made.has_value() == false )
            return false;
        _mansion.emplace( std::move( *made ) );
        return true;
    }

    bool GhostHuntGameModeComponent::startGame()
    {
        const bool bCatalogsBound = followBoundCatalog( _pCatalog ) && followBoundCatalog( _pItemCatalog );
        const bool bDataLoaded    = bCatalogsBound && loadRequired( _areaGraph, _pGraphAsset ) && loadRequired( _lootCatalog, _pLoot );
        if ( bDataLoaded == false )
            return false;
        const AreaDef* const pStart = _pGraphAsset->findArea( _startRoom );
        if ( pStart == nullptr )
        {
            SW_LOG_ERROR_ID( "GhostHunt.UnknownStartRoom", "Ghost hunt game mode: start room '%#' is not on the area graph - the mansion does not open", _startRoom.c_str() );
            return false;
        }
        if ( initializeMansion() == false )
            return false;
        if ( countRooms() == 0 )
        {
            SW_LOG_ERROR_ID( "GhostHunt.NoRoom", "Ghost hunt game mode: no area of the graph is a room of the catalog - the mansion does not open" );
            return false;
        }
        _command        = GhostHuntCommand{};
        _health         = _maxHealth;
        _playerPosition = pStart->getCenter();
        enterRoom( _startRoom );
        return true;
    }

    void GhostHuntGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "GhostHunt.Started", "[GhostHunt] %# rooms to light, %# ghosts in '%#'", countRooms(), getRemainingGhosts(), requireMansion().getCurrentRoom().c_str() );
    }

    bool GhostHuntGameModeComponent::submitPlayerInput( const GhostHuntCommand& command )
    {
        if ( isAcceptingInput() == false )
            return false;
        const bool bPending = _command._bUseTriggered == SW_TRUE;
        _command            = command;
        if ( bPending )
            _command._bUseTriggered = SW_TRUE;
        return true;
    }

    float32 GhostHuntGameModeComponent::getHealthRatio() const
    {
        return DepletionUtil::ratio( _health, _maxHealth );
    }

    float2 GhostHuntGameModeComponent::computeFurniturePosition( const GhostFurnitureDef& furniture ) const
    {
        using Internal             = GhostHuntGameModeComponentInternal;
        const AreaDef* const pArea = _graph.findArea( furniture._room );
        if ( pArea == nullptr )
            return float2{ 0.0f, 0.0f };
        int32 order = 0;
        int32 count = 0;
        for ( const GhostFurnitureDef& other : requireCatalog().getFurniture() )
        {
            if ( other._room != furniture._room )
                continue;
            if ( other._id == furniture._id )
                order = count;
            ++count;
        }
        const float32 column = static_cast<float32>( order ) - static_cast<float32>( count - 1 ) * 0.5f;
        return float2{ pArea->getCenter()._x + column * Internal::kFurnitureSpacing, pArea->_y + pArea->_height - Internal::kFurnitureWallGap };
    }

    void GhostHuntGameModeComponent::enterRoom( const hashed_string& roomID )
    {
        (void)requireMansion().enterRoom( roomID ); // 그래프에 있는 방이라 거절하지 않는다 — 나온 유령은 아래에서 본다
        const AreaDef* const pArea = _graph.findArea( roomID );
        if ( pArea == nullptr )
            return;
        const float2                 center     = pArea->getCenter();
        const vector<GhostInstance>& listGhost  = requireMansion().getEncounter().getGhosts();
        const float32                ghostCount = static_cast<float32>( listGhost.size() );
        for ( size_t index = 0; index < listGhost.size(); ++index )
        {
            const float32 column = static_cast<float32>( index ) - ( ghostCount - 1.0f ) * 0.5f;
            requireMansion().getEncounter().setGhostPosition( listGhost[index]._id, float3{ center._x + column * _ghostSpacing, 0.0f, center._y + pArea->_height * GhostHuntGameModeComponentInternal::kGhostDepthRatio } );
        }
    }

    void GhostHuntGameModeComponent::movePlayer( const float2& delta )
    {
        const AreaGraph::WalkResult walk = _graph.walk( requireMansion().getCurrentRoom(), _playerPosition, delta, _flags );
        _playerPosition                  = walk._position;
        if ( walk._pBlocked != nullptr )
        {
            const GhostDoorResult door = requireMansion().unlockDoor( walk._pBlocked->_type ); // 연결의 종류가 문 id 다
            if ( door == GhostDoorResult::Opened )
                SW_LOG_INFO_ID( "GhostHunt.DoorOpened", "[GhostHunt] door '%#' opened", walk._pBlocked->_type.c_str() );
        }
        if ( walk._pEntered == nullptr )
            return;
        if ( isSucking() )
            requireMansion().getEncounter().stopSuction();
        enterRoom( walk._pEntered->_id );
    }

    void GhostHuntGameModeComponent::applyVacuum( const GhostHuntCommand& command, GameSeconds frameTime )
    {
        const float32   deltaTime = frameTime.count();
        GhostEncounter& encounter = requireMansion().getEncounter();
        if ( command._bVacuum == SW_FALSE )
        {
            if ( isSucking() )
                encounter.stopSuction();
            return;
        }
        const float3 position = getPlayerPosition()._value;
        if ( isSucking() == false )
        {
            for ( const GhostInstance& ghost : encounter.getGhosts() )
            {
                if ( ghost._state == GhostState::Stunned && encounter.startSuction( ghost._id, position ) )
                    break;
            }
        }
        if ( isSucking() )
        {
            const GhostEncounter::SuctionResult suction = encounter.updateSuction( float3::fromHorizontal( command._move ), frameTime );
            movePlayer( float2{ suction._drag._x, suction._drag._z } );
            return;
        }
        for ( const HidingGhostDef& boo : _pCatalog->getHidingGhosts() )
        {
            const HidingGhostInstance* const pBoo       = requireMansion().findHidingGhost( boo._id );
            const GhostFurnitureDef* const   pFurniture = pBoo != nullptr ? _pCatalog->findFurniture( pBoo->_furniture ) : nullptr;
            const bool                       bHere      = pBoo != nullptr && pBoo->_state == HidingGhostState::Revealed && pBoo->_room == requireMansion().getCurrentRoom();
            const bool                       bInReach   = bHere && ( pFurniture == nullptr || ( computeFurniturePosition( *pFurniture ) - _playerPosition ).getLength() <= _useRadius );
            if ( bInReach && requireMansion().damageHidingGhost( boo._id, encounter.computeVacuumPower() * deltaTime ) )
                SW_LOG_INFO_ID( "GhostHunt.BooCaught", "[GhostHunt] caught '%#'", boo._id.c_str() );
        }
    }

    void GhostHuntGameModeComponent::use()
    {
        if ( requireMansion().getEncounter().triggerSurge() )
            return;
        for ( const GhostFurnitureDef& furniture : _pCatalog->getFurniture() )
        {
            const bool bInReach = furniture._room == requireMansion().getCurrentRoom() && ( computeFurniturePosition( furniture ) - _playerPosition ).getLength() <= _useRadius;
            if ( bInReach == false )
                continue;
            if ( furniture._bWorkbench )
            {
                if ( requireMansion().upgradeVacuum( furniture._id ) == false )
                    return; // 동전이 모자라거나 마지막 단계다
                getSoundQueue().queueEvent( _coinsSound );
                SW_LOG_INFO_ID( "GhostHunt.VacuumUpgraded", "[GhostHunt] vacuum stage %# - %# coins left", requireMansion().getEncounter().getVacuumStage(), getCoins() );
                return;
            }
            ItemStackList           loot;
            const uint32            walletRevision = _wallet.getRevision();
            const GhostSearchMode   mode           = furniture.allowsSearch( GhostSearchMode::Shake ) ? GhostSearchMode::Shake : GhostSearchMode::Vacuum;
            const GhostSearchResult result         = requireMansion().searchFurniture( furniture._id, mode, loot ); // 동전 줄은 저택이 지갑에 넣는다
            if ( loot.getItems().empty() == false || _wallet.getRevision() != walletRevision )
                getSoundQueue().queueEvent( _coinsSound );
            for ( const ItemStack& stack : loot.getItems() )
            {
                (void)_bag->addItem( stack._itemID, stack._count ); // 가방이 차면 남은 것은 잃는다(전리품은 열쇠가 아니다)
            }
            if ( result == GhostSearchResult::Found || result == GhostSearchResult::BooFound )
                SW_LOG_INFO_ID( "GhostHunt.Searched", "[GhostHunt] searched '%#' - %#", furniture._id.c_str(), result == GhostSearchResult::BooFound ? "a boo jumps out" : "done" );
            return;
        }
    }

    void GhostHuntGameModeComponent::applyTools( const GhostHuntCommand& command, GameSeconds frameTime )
    {
        const float32   deltaTime = frameTime.count();
        GhostEncounter& encounter = requireMansion().getEncounter();
        const float3    eye       = getPlayerPosition()._value;
        const float3    forward   = getFacing();
        if ( command._bStrobe == SW_TRUE )
            encounter.chargeStrobe( deltaTime );
        else if ( _bStrobeHeld == SW_TRUE )
            (void)encounter.releaseStrobe( eye, forward ); // 기절시킨 수는 이벤트로도 온다
        _bStrobeHeld = command._bStrobe;
        if ( command._bLight == SW_TRUE )
            (void)encounter.shineBeam( eye, forward );
        applyVacuum( command, frameTime );
        if ( command._bUseTriggered == SW_TRUE )
            use();
    }

    void GhostHuntGameModeComponent::moveGhosts( float32 deltaTime )
    {
        const AreaDef* const pArea = _graph.findArea( requireMansion().getCurrentRoom() );
        if ( pArea == nullptr )
            return;
        for ( const GhostInstance& ghost : requireMansion().getEncounter().getGhosts() )
        {
            const bool   bAppeared = ghost._state == GhostState::Visible || ghost._state == GhostState::Attacking;
            const float2 position{ ghost._position._x, ghost._position._z };
            const float2 toPlayer = _playerPosition - position;
            float2       moved    = position;
            if ( bAppeared && toPlayer.getLength() > _ghostReach * 0.5f )
                moved = position + toPlayer * ( _ghostSpeed * deltaTime / toPlayer.getLength() );
            else if ( ghost._state == GhostState::Sucking )
                moved = position + float2{ ghost._fleeDirection._x, ghost._fleeDirection._z } * ( _ghostSpeed * deltaTime );
            else
                continue;
            moved = pArea->clamp( moved, GhostHuntGameModeComponentInternal::kGhostWallGap );
            requireMansion().getEncounter().setGhostPosition( ghost._id, float3::fromHorizontal( moved ) );
        }
    }

    void GhostHuntGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32          deltaTime = frameTime.count();
        const GhostHuntCommand command   = _command;
        _command._bUseTriggered          = SW_FALSE; // 쓴 누름이다
        const float32 moveLength         = command._move.getLength();
        if ( moveLength > MathUtil::kEpsilon && isSucking() == false )
        {
            // 줄다리기 동안 스틱은 당기는 방향이다 — 걷지도 돌아서지도 않는다.
            _facing = command._move * ( 1.0f / moveLength );
            movePlayer( command._move * ( _moveSpeed * deltaTime ) ); // 이동 축은 입력이 길이 1 이하로 양자화해 넘긴다(`GameModeInput`)
        }
        applyTools( command, frameTime );
        moveGhosts( deltaTime );
        requireMansion().update( frameTime );
        settle();
    }

    void GhostHuntGameModeComponent::settle()
    {
        _listGhostEvent.clear();
        requireMansion().pollGhostEvents( _listGhostEvent );
        for ( const GhostEvent& event : _listGhostEvent )
        {
            const GhostInstance* const pGhost = requireMansion().getEncounter().findGhost( event._ghostID );
            const bool                 bHit   = event._type == GhostEventType::AttackLanded && pGhost != nullptr &&
                                                float3::getHorizontalDistance( pGhost->_position, getPlayerPosition()._value ) <= _ghostReach;
            if ( bHit )
                (void)DepletionUtil::take( _health, event._amount ); // 다했는지는 아래에서 본다
            const hashed_string& ghostSound = bHit ? _hurtSound : _arrGhostSound[event._type];
            getSoundQueue().queueEvent( ghostSound );
        }
        _listMansionEvent.clear();
        requireMansion().pollEvents( _listMansionEvent );
        bool bAllLit = false; // 방은 RoomLit 사건으로만 켜져 사건이 온 걸음에만 센다(걸음마다 모든 방을 훑지 않는다)
        for ( const GhostMansionEvent& event : _listMansionEvent )
        {
            getSoundQueue().queueEvent( _arrMansionSound[event._type] );
            if ( event._type == GhostMansionEventType::RoomLit )
            {
                const int32 litCount  = countLitRooms();
                const int32 roomCount = countRooms();
                bAllLit               = litCount == roomCount;
                SW_LOG_INFO_ID( "GhostHunt.RoomLit", "[GhostHunt] '%#' is lit (%# of %#)", event._id.c_str(), litCount, roomCount );
            }
            else if ( event._type == GhostMansionEventType::BooEscaped )
            {
                SW_LOG_INFO_ID( "GhostHunt.BooEscaped", "[GhostHunt] '%#' fled to '%#'", event._id.c_str(), event._room.c_str() );
            }
            else if ( event._type == GhostMansionEventType::KeyAwarded )
            {
                SW_LOG_INFO_ID( "GhostHunt.KeyAwarded", "[GhostHunt] got key '%#'", event._id.c_str() );
            }
        }
        const bool bLost = _health <= 0.0f;
        if ( bLost == false && bAllLit == false )
            return;
        finishMatch( bLost ? MatchResult::Lose : MatchResult::Win );
        SW_LOG_INFO_ID( "GhostHunt.Ended", "[GhostHunt] %# - %# coins", bLost ? "the hunter fell" : "every room is lit", getCoins() );
    }

    void GhostHuntGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        MinigameResultValue::addMoney( outListValue, getCoins() );
    }

    bool GhostHuntGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getPlayerPosition()._value, outFocusObject, outFocusPosition );
    }

    int32 GhostHuntGameModeComponent::countLitRooms() const
    {
        return ContainerUtil::countIf( _graph.getAreas(), [this]( const AreaDef& area )
        { return GhostHuntGameModeComponentInternal::isHaunted( requireCatalog(), area ) && requireMansion().isRoomLit( area._id ); } );
    }

    int32 GhostHuntGameModeComponent::countRooms() const
    {
        int32 count = 0;
        for ( const AreaDef& area : _graph.getAreas() )
        {
            if ( GhostHuntGameModeComponentInternal::isHaunted( requireCatalog(), area ) )
                ++count;
        }
        return count;
    }

    int32 GhostHuntGameModeComponent::getCoins() const
    {
        return static_cast<int32>( _wallet.getBalance( requireCatalog().getCurrency() ) );
    }

    const GhostInstance* GhostHuntGameModeComponent::findFirstGhost() const
    {
        if ( _mansion.has_value() == false )
            return nullptr;
        for ( const GhostInstance& ghost : _mansion->getEncounter().getGhosts() )
        {
            if ( ghost._state != GhostState::Caught )
                return &ghost;
        }
        return nullptr;
    }

    optional<GhostState> GhostHuntGameModeComponent::findGhostState() const
    {
        const GhostInstance* const pGhost = findFirstGhost();
        return pGhost != nullptr ? optional<GhostState>{ pGhost->_state } : nullopt;
    }

    optional<float32> GhostHuntGameModeComponent::findGhostHealth() const
    {
        const GhostInstance* const pGhost = findFirstGhost();
        return pGhost != nullptr ? optional<float32>{ pGhost->_hp } : nullopt;
    }

    bool GhostHuntGameModeComponent::hurtPlayer( float32 damage )
    {
        if ( isAcceptingInput() == false || damage <= 0.0f )
            return false;
        (void)DepletionUtil::take( _health, damage ); // 다했는지는 다음 걸음의 `settle` 이 본다
        return true;
    }

    void GhostHuntGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = GhostHuntGameModeComponentInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 저택은 그래프 · 깃발 · 가방 · 지갑을 빌린다 — 지역 사본에 읽으면 빌린 주소가 사본을 가리킨다. 새로 연 저택에 바로 읽는다(거절되면 베이스가 앞 상태로 되돌린다).
        if ( io.validate( isStarted() ) == false ) // 카탈로그 · 방 그래프 · 전리품 표는 `startGame` 이 묶는다
            return;
        if ( io.isReading() && initializeMansion() == false )
        {
            SW_LOG_ERROR_ID( "GhostHunt.StateNeedsCatalog", "Ghost hunt game mode: the mansion refused to open for the state read" );
            io.fail();
            return;
        }
        if ( io.validateFilled( _mansion ) == false )
            return;
        io.value( _flags );
        io.value( *_bag ); // 저택이 있으면 가방도 있다(`initializeMansion`)
        io.value( _wallet );
        AreaGraph::Progress progress = _graph.captureProgress();
        progress.serializeLists( io );
        io.value( *_mansion ); // 자리 · 체력 · 결과는 상태 칸이다(`GameModeComponent::serializeState`)
        io.validate( io.isWriting() || _graph.findArea( requireMansion().getCurrentRoom() ) != nullptr );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        _graph.restoreProgress( progress );
    }
} // namespace sw
