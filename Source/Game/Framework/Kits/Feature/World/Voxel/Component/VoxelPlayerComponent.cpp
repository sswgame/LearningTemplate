#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelAutoPlayControllerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSignal.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"

namespace sw
{
    namespace
    {
        struct VoxelPlayerComponentInternal
        {
            static constexpr float32 kMaxStepTime    = 0.1f;  ///< 긴 프레임을 자른다
            static constexpr float32 kFallResetDepth = 10.0f; ///< 이만큼 아래로 떨어지면 되돌린다

            static constexpr StateFormatDesc kStateFormat{ "PLYR" };
            static constexpr float32         kCreativeBreakTime = 0.25f;                        ///< 창작 모드에서 블록 하나를 부수는 초(마인크래프트의 5 틱)
            static constexpr int32           kBlueprintRadius   = 2;                            ///< 설계도가 뜨는 상자의 옆 반경(5 x 5)
            static constexpr int32           kBlueprintHeight   = 4;                            ///< 겨눈 블록부터 위로 뜨는 칸 수
            static constexpr Duration        kAttackInterval    = Duration::fromSeconds( 0.5 ); ///< 누르고 있을 때 다시 때리기까지

            /** @brief 폰에서 버튼 @p name 의 칸을 찾습니다. 없으면 오류를 적고 @p outbResolved 를 false 로 둡니다(true 로 되돌리지는 않는다). */
            static optional<int32> resolveButton( const PawnComponent& pawn, const hashed_string& name, const utf8* pRole, bool& outbResolved )
            {
                const optional<int32> slot = pawn.findButton( name );
                if ( slot.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "VoxelPlayer.ButtonNotPawnButton", "[Voxel] %# button '%#' is not in the pawn's button list", pRole, name.c_str() );
                    outbResolved = false;
                }
                return slot;
            }

            /** @brief 카탈로그에서 블록 @p blockID 의 번호를 찾습니다. 없으면 오류를 적고 @p outbKnown 을 false 로 둡니다(true 로 되돌리지는 않는다). */
            static optional<VoxelBlockIndex> findBlockOrReport( const VoxelBlockCatalog& catalog, const hashed_string& blockID, bool& outbKnown )
            {
                const optional<VoxelBlockIndex> index = catalog.findBlockIndex( blockID );
                if ( index.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "VoxelPlayer.BlockNotBlockCatalog", "[Voxel] block '%#' is not in the block catalog", blockID.c_str() );
                    outbKnown = false;
                }
                return index;
            }

            /** @brief 블록을 부수면 얻는 아이템 id 입니다. 블록 데이터의 `drop` 값이고(풀은 흙, 돌은 조약돌), 없으면 블록 자신입니다. */
            static const hashed_string& findDropID( const VoxelBlockDef& block ) { return block._dropID.empty() ? block._id : block._dropID; }
        };

        /** @brief 몸의 위치 · 가방을 모든 게임의 상태 스냅샷에 싣는다(게임마다 올리지 않는다). */
        const StatefulComponentAutoRegister<VoxelPlayerComponent> s_voxelPlayerComponentStateRegistration{ "VoxelPlayerComponent" };
    } // namespace

    VoxelPlayerComponent::VoxelPlayerComponent( GameObject& owner )
        : GameComponent{ owner }
        , _body{}
        , _survival{}
        , _pItems{}
        , _pRecipes{}
        , _pNeeds{}
        , _target{}
        , _listPendingEdit{}
        , _blueprint{}
        , _soundQueue{}
        , _restore{}
        , _intentSlots{}
        , _startPosition{}
        , _breakProgress{ 0.0f }
        , _placeCooldown{}
        , _bSleepRequested{ SW_FALSE }
        , _bHasTarget{ SW_FALSE }
        , _bBodyPlaced{ SW_FALSE }
        , _bFlushScheduled{ SW_FALSE }
        , _bRespawnLift{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    VoxelPlayerComponent::~VoxelPlayerComponent() = default;

    void VoxelPlayerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bBodyPlaced = SW_FALSE;
        // 물 블록과 처음 가방은 씬 데이터에 적힌 이름입니다. 카탈로그나 이름이 틀리면 플레이어를 만들지 않고, 이유는 오류 로그에 남깁니다.
        const VoxelBlockCatalog* pCatalog = GameInstanceSubsystem::findSubsystem<const VoxelBlockCatalog>();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.NoVoxelBlockCatalogGameService", "[Voxel] no VoxelBlockCatalog game service - the player cannot start" );
            setCanEverTick( false );
            return;
        }
        if ( applyStartData( *pCatalog ) == false )
        {
            setCanEverTick( false );
            return;
        }
        FirstPersonCameraComponent*   pCamera   = getOwner().getComponent<FirstPersonCameraComponent>();
        const VoxelGameModeComponent* pGameMode = findGameMode<VoxelGameModeComponent>();
        // 자동 플레이에서는 플레이어 조종자가 폰을 조종하지 않으므로 마우스도 잠그지 않습니다. 시점은 AI 가 정하며 `setAngles` 가 조종 회전을 요청합니다.
        PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr )
        {
            if ( resolveIntentSlots( *pPawn ) == false )
            {
                setCanEverTick( false );
                return;
            }
            // 자동 플레이면 플레이어 조종자가 먼저 폰을 가져가지 못하게 합니다. 가져가면 마우스 잠금이 한 프레임 걸렸다 풀립니다. 디렉터가 AI 를 빙의시킵니다.
            if ( pGameMode != nullptr && pGameMode->isAutoPlayOn() )
                pPawn->setAutoPossess( PawnAutoPossess::None );
        }
        // 설정은 몸을 놓는 시점과 따로 넣는다. 세이브 복원이 `_bBodyPlaced` 만 켜면 `initializeBody` 가 불리지 않아 `_maxStep` 0 → 걸음 수 INT_MAX 로 틱이 멈춘다.
        _body.setSettings( _bodySettings );
        if ( pGameMode != nullptr && pGameMode->isStarted() )
            initializeBody( *pGameMode );
        // 시작 시점은 새 판에서만 둔다. 코덱 상태를 받은 플레이어는 폰이 상태로 받은 조종 회전에서 잇는다.
        if ( _restore.open( *this ) == GameStateInitResult::Fresh && pCamera != nullptr )
            pCamera->setAngles( _startYaw.radians(), _startPitch.radians() );
    }

    void VoxelPlayerComponent::onEndPlay()
    {
        _restore.close();
        Component::onEndPlay();
    }

    void VoxelPlayerComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return;
        // 앞 판에서 쌓은 편집을 플러시가 읽은 판에 쓰지 않게 한다. 다시 지은 인스턴스(처음 값)와 같다.
        _listPendingEdit.clear();
        _pendingHit      = 0;
        _cartRequest     = CartRequest::None;
        _cartDrive       = float3{};
        _seenMobDamage   = kResyncDamage;
        _bSleepRequested = SW_FALSE;
        _breakProgress   = 0.0f;
        _bHasTarget      = SW_FALSE;
        _placeCooldown.clear();
    }

    void VoxelPlayerComponent::serializeState( StateIO& io )
    {
        io.header( VoxelPlayerComponentInternal::kStateFormat );
        float3             position    = _body.getPosition();
        VoxelSurvivalState survival    = _survival;
        uint8              bBodyPlaced = static_cast<uint8>( _bBodyPlaced );
        io.value( position );
        io.value( survival );
        io.flag( bBodyPlaced );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 큰 값 · NaN 은 블록 좌표의 정수 변환을 깨뜨린다. 월드 밖이어도 안전한 값이면 받는다(떨어져 처음 위치로 돌아온다).
        if ( io.validate( VoxelBody::isAcceptablePosition( position ) ) == false )
            return;
        _survival      = std::move( survival );
        _seenMobDamage = kResyncDamage;
        if ( bBodyPlaced != SW_FALSE )
        {
            // 몸을 놓기 전에 기록한 상태라면 처음 위치(다음 틱)에서 시작합니다.
            _body.setPosition( position );
            _bBodyPlaced = SW_TRUE;
        }
    }

    void VoxelPlayerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        FirstPersonCameraComponent*   pCamera         = getOwner().getComponent<FirstPersonCameraComponent>();
        const PawnComponent*          pPawn           = getOwner().getComponent<PawnComponent>();
        const VoxelGameModeComponent* pGameMode       = findGameMode<VoxelGameModeComponent>();
        const VoxelBlockCatalog*      pCatalog        = GameInstanceSubsystem::findSubsystem<const VoxelBlockCatalog>();
        const bool                    bNotReadyToTick = pCamera == nullptr || pPawn == nullptr || pGameMode == nullptr || pCatalog == nullptr || pGameMode->isStarted() == false || context.getDeltaTime().count() <= 0.0f;
        if ( bNotReadyToTick )
            return;
        if ( _bBodyPlaced == SW_FALSE )
            initializeBody( *pGameMode );
        const GameSeconds stepTime{ MathUtil::min( context.getDeltaTime().count(), VoxelPlayerComponentInternal::kMaxStepTime ) }; // 긴 프레임을 자른 게임 시간
        const float32     step = stepTime.count();

        float3 wish{ 0.0f, 0.0f, 0.0f };
        bool   bJump   = false;
        bool   bSprint = false;
        bool   bBreak  = false;
        bool   bPlace  = false;
        readIntent( *pPawn, wish, bJump, bSprint, bBreak, bPlace );

        const VoxelWorld&    world         = pGameMode->getWorld();
        const float3&        bodyPosition  = _body.getPosition();
        const bool           bChunkPending = world.isAwaitingChunk( GridTopology::floorToCoordinate( bodyPosition._x ), GridTopology::floorToCoordinate( bodyPosition._z ) );
        const VoxelRailCart& cart          = pGameMode->getCart();
        _cartDrive                         = cart.isRidden() ? wish : float3{};
        if ( cart.isRidden() )
        {
            _body.setPosition( cart.getPosition() );
        }
        else if ( bChunkPending == false )
        {
            if ( _bRespawnLift == SW_TRUE )
            {
                _body.liftOutOfBlocks( world ); // 처음 자리에 그 사이 쌓인 블록 위로 올린다(청크가 올라온 뒤에야 블록이 보인다)
                _bRespawnLift = SW_FALSE;
            }
            const bool bWasOnGround = _body.isOnGround();
            _body.step( world, wish, bJump, bSprint, step );
            if ( bWasOnGround == false && _body.isOnGround() )
                _soundQueue.queueEvent( _landSound );
        }
        // 월드 밖은 비어 있어(`VoxelWorld::isSolid`) 가장자리를 넘거나 바닥을 뚫은 몸은 여기까지 떨어진다. 처음 위치로 되돌린다.
        if ( _body.getPosition()._y < -VoxelPlayerComponentInternal::kFallResetDepth )
            respawn( *pGameMode );
        placeCameraEye( *pCamera );

        updateTarget( *pGameMode, *pCamera );
        const bool bAttacked = updateAttack( step, *pGameMode, *pCamera, bBreak );
        const bool bAtCart   = bAttacked == false && updateCartBreak( *pPawn, *pGameMode, *pCamera );
        updateBreaking( step, *pCatalog, bBreak && bAttacked == false && bAtCart == false );
        updateCrafting( *pPawn, *pCatalog );
        _survival.update( step );
        updateNeeds( step, *pGameMode );
        // 버튼을 누르고 있으면 간격마다 하나씩 놓습니다. 지나간 시간을 이어서 세므로 놓기 빈도가 프레임 시간에 좌우되지 않습니다(`Countdown::updateRepeat`).
        // 겨눈 것이 스위치면 놓지 않고, 누른 순간에만 켜고 끈다(마인크래프트의 레버).
        const optional<VoxelBlockIndex> toggled = _bHasTarget == SW_TRUE ? VoxelSignal::findToggled( *pCatalog, _target._blockIndex ) : nullopt;
        if ( toggled.has_value() && pPawn->wasButtonTriggered( _intentSlots._place ) )
        {
            _listPendingEdit.push_back( BlockEdit{ _target._block, *toggled } );
            _soundQueue.queueEvent( _placeSound );
        }
        const bool bPressedUse = toggled.has_value() == false && pPawn->wasButtonTriggered( _intentSlots._place );
        const bool bUsed       = bPressedUse && ( useCart( *pGameMode, *pCamera ) || useTargetOrFood( *pCatalog ) );
        // 간격은 누르고 있을 때의 반복에만 든다. 새로 누른 것은 바로 놓는다(남은 간격에 걸리면 그 누름이 버려진다).
        if ( bPressedUse )
            _placeCooldown.clear();
        const bool bPlaceDue = _placeCooldown.updateRepeat( stepTime, _placeInterval, bPlace );
        const bool bTaken    = toggled.has_value() || bUsed; // 스위치 · 침대 · 음식이 우클릭을 썼다
        if ( bPlaceDue && bTaken == false )
            placeBlock( *pGameMode, *pCatalog );
        updateBlueprint( *pPawn, *pGameMode );
        const bool bPendingChange = _listPendingEdit.empty() == false || _bSleepRequested == SW_TRUE;
        const bool bPendingAction = _pendingHit != 0 || _cartRequest != CartRequest::None;
        const bool bPendingOutput = _soundQueue.isEmpty() == false || bPendingAction;
        if ( bPendingChange || bPendingOutput )
            scheduleFlush();
    }

    bool VoxelPlayerComponent::tryGetTarget( VoxelCoord& outBlock ) const
    {
        if ( _bHasTarget == SW_FALSE )
            return false;
        outBlock = _target._block;
        return true;
    }

    optional<PawnControllerType> VoxelPlayerComponent::findControllerType() const
    {
        return ControlSystem::findControllerType( getOwner().getComponent<PawnComponent>() );
    }

    // ------------------------------------------------------------------------------
    // 몸과 손(DuringPhysics): 자기 오브젝트를 바꾸고, 월드는 읽기만 합니다.
    // ------------------------------------------------------------------------------
    void VoxelPlayerComponent::initializeBody( const VoxelGameModeComponent& gameMode )
    {
        _startPosition = gameMode.findSpawnPosition();
        _body.setPosition( _startPosition._value );
        _bBodyPlaced                        = SW_TRUE;
        FirstPersonCameraComponent* pCamera = getOwner().getComponent<FirstPersonCameraComponent>();
        if ( pCamera != nullptr )
            placeCameraEye( *pCamera );
    }

    void VoxelPlayerComponent::placeCameraEye( FirstPersonCameraComponent& camera )
    {
        camera.setEyePosition( getOwner().getManager()->getWorldOrigin().toLocal( _body.getEyePosition() ) ); // 복셀 월드는 절대 자리다
    }

    bool VoxelPlayerComponent::resolveIntentSlots( const PawnComponent& pawn )
    {
        bool bResolved             = true;
        _intentSlots._jump         = VoxelPlayerComponentInternal::resolveButton( pawn, _jumpButton, "jump", bResolved );
        _intentSlots._sprint       = VoxelPlayerComponentInternal::resolveButton( pawn, _sprintButton, "sprint", bResolved );
        _intentSlots._break        = VoxelPlayerComponentInternal::resolveButton( pawn, _breakButton, "break", bResolved );
        _intentSlots._place        = VoxelPlayerComponentInternal::resolveButton( pawn, _placeButton, "place", bResolved );
        _intentSlots._copy         = VoxelPlayerComponentInternal::resolveButton( pawn, _copyButton, "copy", bResolved );
        _intentSlots._paste        = VoxelPlayerComponentInternal::resolveButton( pawn, _pasteButton, "paste", bResolved );
        _intentSlots._recipe       = VoxelPlayerComponentInternal::resolveButton( pawn, _recipeButton, "recipe", bResolved );
        _intentSlots._craft        = VoxelPlayerComponentInternal::resolveButton( pawn, _craftButton, "craft", bResolved );
        _intentSlots._bag          = VoxelPlayerComponentInternal::resolveButton( pawn, _bagButton, "bag", bResolved );
        _intentSlots._mode         = VoxelPlayerComponentInternal::resolveButton( pawn, _modeButton, "mode", bResolved );
        _intentSlots._hotbarScroll = pawn.findAnalog( _hotbarScrollAnalog );
        if ( _intentSlots._hotbarScroll.has_value() == false )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.HotbarScrollAnalogNot", "[Voxel] hotbar scroll analog '%#' is not in the pawn's analog list", _hotbarScrollAnalog.c_str() );
            bResolved = false;
        }
        if ( _listSlotButton.size() != static_cast<size_t>( VoxelSurvivalState::kHotbarSlotCount ) )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.PlayerNeedsSlotButtons", "[Voxel] the player needs %# slot buttons, has %#", VoxelSurvivalState::kHotbarSlotCount, static_cast<uint32>( _listSlotButton.size() ) );
            return false;
        }
        for ( int32 slotIndex = 0; slotIndex < VoxelSurvivalState::kHotbarSlotCount; ++slotIndex )
        {
            _intentSlots._arrSlot[slotIndex] = VoxelPlayerComponentInternal::resolveButton( pawn, _listSlotButton[static_cast<size_t>( slotIndex )], "hotbar slot", bResolved );
        }
        return bResolved;
    }

    bool VoxelPlayerComponent::applyStartData( const VoxelBlockCatalog& catalog )
    {
        _pItems             = _itemCatalog.load().snapshot();
        _pRecipes           = _recipeCatalog.load().snapshot();
        _pNeeds             = _needCatalog.load().snapshot();
        const bool bBagData = _pItems != nullptr && _pRecipes != nullptr;
        if ( bBagData == false || _pNeeds == nullptr )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.ItemCatalogNotLoaded", "[Voxel] item catalog '%#', recipe catalog '%#' or need catalog '%#' did not load", _itemCatalog.path(), _recipeCatalog.path(), _needCatalog.path() );
            return false;
        }
        bool bKnown = _pItems->validateStatNames( VoxelItemStat::kArrName );
        for ( const hashed_string needID : { hashed_string( VoxelSurvivalState::kHealthNeed ), hashed_string( VoxelSurvivalState::kHungerNeed ) } )
        {
            if ( _pNeeds->findNeed( needID ) == nullptr )
            {
                SW_LOG_ERROR_ID( "VoxelPlayer.NeedMissing", "[Voxel] the need catalog has no '%#'", needID.c_str() );
                bKnown = false;
            }
        }
        if ( const optional<VoxelBlockIndex> water = VoxelPlayerComponentInternal::findBlockOrReport( catalog, _waterBlock.key(), bKnown ) )
            _body.setWaterBlock( *water );
        // 부수면 얻는 것은 아이템이다. 아이템 표에 없는 블록은 캐는 순간 사라지므로 시작에서 멈춘다.
        for ( const VoxelBlockDef& block : catalog.getBlocks() )
        {
            const hashed_string& dropID = VoxelPlayerComponentInternal::findDropID( block );
            if ( block._bBreakable != SW_FALSE && _pItems->find( dropID ) == nullptr )
            {
                SW_LOG_ERROR_ID( "VoxelPlayer.BlockHasNoItem", "[Voxel] block '%#' drops '%#' which is not an item", block._id.c_str(), dropID.c_str() );
                bKnown = false;
            }
        }
        _survival.initialize( *_pItems, *_pRecipes, *_pNeeds );
        for ( const CatalogKey<ItemDef>& itemID : _listStartItem )
        {
            if ( _pItems->find( itemID.key() ) == nullptr )
            {
                SW_LOG_ERROR_ID( "VoxelPlayer.StartItemNotItem", "[Voxel] start item '%#' is not in the item catalog", itemID.key().c_str() );
                bKnown = false;
                continue;
            }
            (void)_survival.give( itemID.key(), _pItems->getMaxStack( itemID.key() ) );
        }
        if ( _pItems->find( _cartItem.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.CartItemNotItem", "[Voxel] cart item '%#' is not in the item catalog", _cartItem.c_str() );
            bKnown = false;
        }
        return bKnown;
    }

    void VoxelPlayerComponent::updateCrafting( const PawnComponent& pawn, const VoxelBlockCatalog& catalog )
    {
        if ( pawn.wasButtonTriggered( _intentSlots._mode ) )
        {
            _bCreative = _bCreative == false;
            SW_LOG_INFO_ID( "VoxelPlayer.ModeChanged", "[Voxel] %# mode", _bCreative ? "creative" : "survival" );
        }
        if ( pawn.wasButtonTriggered( _intentSlots._bag ) )
            (void)_survival.swapSelectedWithBag();
        const VoxelBlockDef* pTarget = _bHasTarget == SW_TRUE ? catalog.findBlock( _target._blockIndex ) : nullptr;
        const hashed_string  station = pTarget != nullptr ? pTarget->_station : hashed_string{};
        if ( pawn.wasButtonTriggered( _intentSlots._recipe ) )
            SW_LOG_INFO_ID( "VoxelPlayer.RecipeSelected", "[Voxel] recipe '%#'", _survival.cycleRecipe( station ).c_str() );
        if ( pawn.wasButtonTriggered( _intentSlots._craft ) == false )
            return;
        bool bDone = false;
        if ( station.empty() == false && station == _enchantStation )
            bDone = _survival.enchant() == InventoryCommandResult::Ok;
        else
            bDone = _survival.craft( station ) == CraftResult::Ok;
        if ( bDone == false )
        {
            SW_LOG_INFO_ID( "VoxelPlayer.CraftRefused", "[Voxel] cannot craft '%#' here", _survival.getRecipeID().c_str() );
            return;
        }
        ++_craftedCount;
        _soundQueue.queueEvent( _placeSound );
    }

    void VoxelPlayerComponent::readIntent( const PawnComponent& pawn, float3& outWish, bool& outbJump, bool& outbSprint, bool& outbBreak, bool& outbPlace )
    {
        // 이동 축은 조종 요(yaw)를 기준으로 합니다. 1인칭 카메라가 앞쪽 그룹에서 같은 조종 회전으로 시점을 정해 두었습니다. 위아래 축은 쓰지 않으며, 물에서는 점프가 헤엄이 됩니다.
        const ControlIntent& intent = pawn.getIntent();
        const float3         move   = intent.computeWorldMove();
        outWish                     = float3{ move._x, 0.0f, move._z };
        outbJump                    = pawn.isButtonDown( _intentSlots._jump );
        outbSprint                  = pawn.isButtonDown( _intentSlots._sprint );
        outbBreak                   = pawn.isButtonDown( _intentSlots._break );
        outbPlace                   = pawn.isButtonDown( _intentSlots._place ); // 처음 누른 틱도 누른 것으로 봅니다. 놓기 간격은 `_placeCooldown` 이 거릅니다.

        const int32 previousSlot = _survival.getSelectedIndex();
        for ( int32 slotIndex = 0; slotIndex < VoxelSurvivalState::kHotbarSlotCount; ++slotIndex )
        {
            if ( pawn.wasButtonTriggered( _intentSlots._arrSlot[slotIndex] ) )
                _survival.select( slotIndex );
        }
        const float32 scroll = _intentSlots._hotbarScroll.has_value() ? intent._arrAnalog[*_intentSlots._hotbarScroll] : 0.0f;
        if ( scroll != 0.0f )
            _survival.selectRelative( scroll > 0.0f ? -1 : 1 );
        if ( previousSlot != _survival.getSelectedIndex() )
            SW_LOG_INFO_ID( "VoxelPlayer.SlotX", "[Voxel] slot %#: %# x%#", _survival.getSelectedIndex() + 1, _survival.getSelectedSlot()._itemID.c_str(), _survival.getSelectedSlot()._count );
    }

    void VoxelPlayerComponent::updateTarget( const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera )
    {
        VoxelRayHit hit;
        const bool  bHit             = VoxelRayHit::raycast( gameMode.getWorld(), _body.getEyePosition(), camera.getLook().getForward(), _reachDistance, hit );
        const bool  bBreakTargetLost = bHit == false || hit._block != _target._block || _bHasTarget == SW_FALSE;
        if ( bBreakTargetLost )
            _breakProgress = 0.0f; // 다른 블록을 보면 처음부터 다시 부숩니다.
        _bHasTarget = bHit ? SW_TRUE : SW_FALSE;
        if ( bHit )
            _target = hit;
    }

    void VoxelPlayerComponent::updateBreaking( float32 deltaTime, const VoxelBlockCatalog& catalog, bool bBreakHeld )
    {
        if ( bBreakHeld == false || _bHasTarget == SW_FALSE )
        {
            _breakProgress = 0.0f;
            return;
        }
        const VoxelBlockDef* pBlock = catalog.findBlock( _target._blockIndex );
        if ( pBlock == nullptr || pBlock->_bBreakable == SW_FALSE )
            return;
        const VoxelMining mining    = _survival.evaluateMining( *pBlock );
        const float32     breakTime = _bCreative ? VoxelPlayerComponentInternal::kCreativeBreakTime : mining._seconds;
        _breakProgress += deltaTime / breakTime;
        if ( _breakProgress < 1.0f )
            return;

        // 월드는 틱이 끝난 뒤 디렉터가 바꿉니다. 여기서는 손에 든 블록과 개수만 바로 바꿉니다.
        _listPendingEdit.push_back( BlockEdit{ _target._block, kVoxelAirBlock } );
        _soundQueue.queueEvent( _breakSound );
        ++_brokenCount;
        _breakProgress = 0.0f;
        if ( _bCreative == false )
            _survival.applyMining( mining, VoxelPlayerComponentInternal::findDropID( *pBlock ) );
        _bHasTarget = SW_FALSE;
    }

    void VoxelPlayerComponent::placeBlock( const VoxelGameModeComponent& gameMode, const VoxelBlockCatalog& catalog )
    {
        if ( _bHasTarget == SW_FALSE )
            return;
        const VoxelWorld& world = gameMode.getWorld();
        const VoxelCoord  cell  = _target._previous;
        if ( _body.overlapsBlock( cell ) || world.isInside( cell._x, cell._y, cell._z ) == false )
            return; // 몸과 겹치는 곳이나 월드 밖에는 놓지 않습니다.
        const VoxelBlockIndex existing = world.getBlock( cell );
        if ( existing != kVoxelAirBlock && catalog.isSolid( existing ) )
            return;
        const InventorySlot&            held  = _survival.getSelectedSlot();
        const optional<VoxelBlockIndex> block = held.isEmpty() ? nullopt : catalog.findBlockIndex( held._itemID );
        if ( block.has_value() == false )
            return; // 블록이 아닌 아이템(도구 · 음식 · 재료)은 놓지 않는다
        if ( _bCreative == false && _survival.consumeSelected() == false )
            return;
        _listPendingEdit.push_back( BlockEdit{ cell, *block } );
        _soundQueue.queueEvent( _placeSound );
        ++_placedCount;
    }

    bool VoxelPlayerComponent::useTargetOrFood( const VoxelBlockCatalog& catalog )
    {
        const VoxelBlockDef* const pTarget       = _bHasTarget == SW_TRUE ? catalog.findBlock( _target._blockIndex ) : nullptr;
        const bool                 bStationBlock = pTarget != nullptr && _bedStation.empty() == false;
        if ( bStationBlock && pTarget->_station == _bedStation )
        {
            _bSleepRequested = SW_TRUE;
            return true;
        }
        if ( _bCreative || _survival.eatSelected() == false )
            return false;
        _soundQueue.queueEvent( _placeSound );
        return true;
    }

    void VoxelPlayerComponent::updateNeeds( float32 deltaTime, const VoxelGameModeComponent& gameMode )
    {
        if ( _bCreative )
        {
            _seenMobDamage = kResyncDamage;
            return;
        }
        const int32 dealtDamage = gameMode.getMobs().getDealtDamage();
        if ( _seenMobDamage != kResyncDamage )
            _survival.damage( static_cast<float32>( dealtDamage - _seenMobDamage ) );
        _seenMobDamage = dealtDamage;
        _survival.advanceNeeds( deltaTime );
        if ( _survival.getHealth() > 0.0f )
            return;
        SW_LOG_INFO_ID( "VoxelPlayer.Died", "[Voxel] the player died and starts again" );
        _survival.revive();
        if ( gameMode.getCart().isRidden() )
            _cartRequest = CartRequest::Abandon;
        respawn( gameMode );
    }

    void VoxelPlayerComponent::respawn( const VoxelGameModeComponent& gameMode )
    {
        _body.setPosition( gameMode.findSpawnPosition()._value );
        _bRespawnLift = SW_TRUE;
    }

    bool VoxelPlayerComponent::updateAttack( float32 deltaTime, const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera, bool bAttackHeld )
    {
        const GameSeconds step{ deltaTime };
        if ( bAttackHeld == false )
        {
            (void)_attackWait.updateRepeat( step, VoxelPlayerComponentInternal::kAttackInterval, false );
            return false;
        }
        const float32 reach = _bHasTarget == SW_TRUE ? _target._distance : _reachDistance;
        float32       distance{ 0.0f };
        const uint32  spawnID = gameMode.getMobs().findHit( _body.getEyePosition(), camera.getLook().getForward(), reach, distance );
        if ( _attackWait.updateRepeat( step, VoxelPlayerComponentInternal::kAttackInterval, spawnID != 0 ) )
        {
            _pendingHit       = spawnID;
            _pendingHitDamage = _survival.getAttackDamage();
            _soundQueue.queueEvent( _breakSound );
        }
        return spawnID != 0;
    }

    bool VoxelPlayerComponent::isCartTargeted( const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera ) const
    {
        const VoxelRailCart&    cart     = gameMode.getCart();
        const optional<float32> distance = cart.findHitDistance( _body.getEyePosition(), camera.getLook().getForward(), _reachDistance );
        if ( distance.has_value() == false )
            return false;
        // 수레는 레일 칸 안에 있어 그 칸의 블록이 광선에 먼저 맞는다.
        const bool bInFront = _bHasTarget == SW_FALSE || *distance < _target._distance;
        return bInFront || cart.isOnCell( _target._block );
    }

    bool VoxelPlayerComponent::updateCartBreak( const PawnComponent& pawn, const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera )
    {
        if ( gameMode.getCart().isRidden() || isCartTargeted( gameMode, camera ) == false )
            return false;
        if ( pawn.wasButtonTriggered( _intentSlots._break ) )
        {
            _cartRequest = CartRequest::PickUp;
            _soundQueue.queueEvent( _breakSound );
        }
        return true;
    }

    bool VoxelPlayerComponent::useCart( const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera )
    {
        const VoxelRailCart& cart = gameMode.getCart();
        if ( cart.isRidden() )
        {
            _cartRequest = CartRequest::Dismount;
        }
        else if ( isCartTargeted( gameMode, camera ) )
        {
            _cartRequest = CartRequest::Board;
        }
        else
        {
            const bool bRailTargeted = _bHasTarget == SW_TRUE && _target._blockIndex == gameMode.getRailBlock();
            const bool bHoldsCart    = _survival.getSelectedSlot()._itemID == _cartItem.key();
            const bool bCanPlace     = bRailTargeted && bHoldsCart;
            if ( bCanPlace == false || cart.isPlaced() )
                return false;
            _cartRequest = CartRequest::Place;
        }
        _soundQueue.queueEvent( _placeSound );
        return true;
    }

    void VoxelPlayerComponent::flushCart( VoxelGameModeComponent& gameMode )
    {
        switch ( _cartRequest )
        {
            case CartRequest::None:
            {
                break;
            }
            case CartRequest::Place:
            {
                const bool bPlaced = gameMode.placeCart( _target._block );
                if ( bPlaced && _bCreative == false )
                    (void)_survival.consumeSelected();
                break;
            }
            case CartRequest::Board:
            {
                (void)gameMode.boardCart();
                break;
            }
            case CartRequest::Dismount:
            {
                gameMode.dismountCart();
                _body.setPosition( gameMode.getCart().findDismountPosition( gameMode.getWorld() ) );
                break;
            }
            case CartRequest::Abandon:
            {
                gameMode.dismountCart();
                break;
            }
            case CartRequest::PickUp:
            {
                const bool bRemoved = gameMode.removeCart();
                if ( bRemoved && _bCreative == false )
                    (void)_survival.give( _cartItem.key(), 1 );
                break;
            }
        }
        _cartRequest = CartRequest::None;
    }

    string VoxelPlayerComponent::describeTargetStation() const
    {
        const VoxelBlockCatalog* const pCatalog = GameInstanceSubsystem::findSubsystem<const VoxelBlockCatalog>();
        const VoxelBlockDef* const     pTarget  = pCatalog != nullptr && _bHasTarget == SW_TRUE ? pCatalog->findBlock( _target._blockIndex ) : nullptr;
        return pTarget != nullptr ? string( pTarget->_station.c_str() ) : string{};
    }

    int32 VoxelPlayerComponent::computeBodyLight() const
    {
        const VoxelGameModeComponent* pGameMode = findGameMode<VoxelGameModeComponent>();
        if ( pGameMode == nullptr || pGameMode->isStarted() == false )
            return 0;
        // 발은 바닥 경계보다 살짝 아래(몸의 여유 안)에 설 수 있어 발 칸에서 한 칸 올려 구하지 않는다.
        const VoxelCoord eye = VoxelCoord::fromPosition( _body.getEyePosition() );
        VoxelLight       light;
        light.compute( pGameMode->getWorld(), eye._x, eye._z, 1, 1, VoxelLight::computeSkyLevel( pGameMode->getHourOfDay() ) );
        return light.getLevel( eye._x, eye._y, eye._z );
    }

    void VoxelPlayerComponent::updateBlueprint( const PawnComponent& pawn, const VoxelGameModeComponent& gameMode )
    {
        // 설계도는 재료를 쓰지 않으므로 창작 모드의 도구다(마인크래프트의 구조 블록 · WorldEdit 와 같은 자리).
        if ( _bCreative == false || _bHasTarget == SW_FALSE )
            return;
        const VoxelWorld& world = gameMode.getWorld();
        if ( pawn.wasButtonTriggered( _intentSlots._copy ) )
        {
            const uint32 copiedCount = _blueprint.capture( world, _target._block, VoxelPlayerComponentInternal::kBlueprintRadius, VoxelPlayerComponentInternal::kBlueprintHeight );
            SW_LOG_INFO_ID( "VoxelPlayer.BlueprintCopied", "[Voxel] copied %# blocks", copiedCount );
        }
        if ( pawn.wasButtonTriggered( _intentSlots._paste ) == false )
            return;
        for ( const VoxelBlueprintCell& cell : _blueprint.getCells() )
        {
            const VoxelCoord coord = _target._previous + cell._offset;
            if ( world.isInside( coord._x, coord._y, coord._z ) == false || _body.overlapsBlock( coord ) )
                continue;
            _listPendingEdit.push_back( BlockEdit{ coord, cell._block } );
            ++_placedCount;
        }
    }

    // ------------------------------------------------------------------------------
    // 틱이 끝난 뒤(게임 스레드)
    // ------------------------------------------------------------------------------
    void VoxelPlayerComponent::scheduleFlush()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _bFlushScheduled == SW_TRUE )
            return;
        _bFlushScheduled = SW_TRUE;
        pManager->executeOrDeferPostTickOnComponent( *this, []( VoxelPlayerComponent& player )
        { player.flushPending(); } );
    }

    void VoxelPlayerComponent::flushPending()
    {
        _bFlushScheduled                   = SW_FALSE;
        const GameObjectManager* pManager  = findManager();
        VoxelGameModeComponent*  pGameMode = pManager != nullptr ? findMutableGameMode<VoxelGameModeComponent>( *pManager ) : nullptr;
        for ( const BlockEdit& edit : _listPendingEdit )
        {
            if ( pGameMode != nullptr )
                (void)pGameMode->applyBlockEdit( edit._coord, edit._block ); // 월드 밖의 좌표는 앞에서 이미 걸러졌습니다.
        }
        _listPendingEdit.clear();
        if ( _pendingHit != 0 && pGameMode != nullptr )
            pGameMode->applyMobHit( _pendingHit, _pendingHitDamage );
        _pendingHit = 0;
        if ( pGameMode != nullptr )
            flushCart( *pGameMode );
        const bool bSleep = _bSleepRequested == SW_TRUE && pGameMode != nullptr;
        if ( bSleep && pGameMode->sleepUntilMorning() == false )
            SW_LOG_INFO_ID( "VoxelPlayer.CannotSleep", "[Voxel] you can only sleep at night" );
        _bSleepRequested = SW_FALSE;
        _soundQueue.playAll();
    }
} // namespace sw
