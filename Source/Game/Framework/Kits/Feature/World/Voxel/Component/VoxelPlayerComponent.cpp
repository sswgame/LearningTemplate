#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Catalog/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelAutoPlayControllerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct VoxelPlayerComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "PLYR" };

            /** @brief 폰에서 버튼 @p name 의 칸을 찾습니다. 없으면 오류를 적고 @p outResolved 를 false 로 둡니다(true 로 되돌리지는 않는다). */
            static optional<int32> resolveButton( const PawnComponent& pawn, const hashed_string& name, const utf8* pRole, bool& outResolved )
            {
                const optional<int32> slot = pawn.findButton( name );
                if ( slot.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "VoxelPlayer.ButtonNotPawnButton", "[Voxel] %# button '%#' is not in the pawn's button list", pRole, name.c_str() );
                    outResolved = false;
                }
                return slot;
            }

            /** @brief 카탈로그에서 블록 @p blockID 의 번호를 찾습니다. 없으면 오류를 적고 @p outKnown 을 false 로 둡니다(true 로 되돌리지는 않는다). */
            static optional<VoxelBlockIndex> findBlockOrReport( const VoxelBlockCatalog& catalog, const hashed_string& blockID, bool& outKnown )
            {
                const optional<VoxelBlockIndex> index = catalog.findBlockIndex( blockID );
                if ( index.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "VoxelPlayer.BlockNotBlockCatalog", "[Voxel] block '%#' is not in the block catalog", blockID.c_str() );
                    outKnown = false;
                }
                return index;
            }

            /** @brief 블록을 부수면 얻는 블록입니다. 블록 데이터의 `drop` 값이고(풀은 흙, 돌은 조약돌), 없으면 자기 자신입니다. 부수지 못하는 블록이면 공기 블록을 반환합니다. */
            static VoxelBlockIndex findDrop( const VoxelBlockCatalog& catalog, VoxelBlockIndex block )
            {
                const VoxelBlockDef* pBlock = catalog.findBlock( block );
                if ( pBlock == nullptr || pBlock->_bBreakable == SW_FALSE )
                    return kVoxelAirBlock;
                return pBlock->_dropID.empty() ? block : catalog.findBlockIndex( pBlock->_dropID ).value(); // 카탈로그 읽기가 모르는 drop 을 거절했다 — 없으면 멈춘다
            }
        };

        /** @brief 몸의 위치 · 핫바를 모든 게임의 상태 스냅샷에 싣는다(게임마다 올리지 않는다). */
        const StatefulComponentRegistrar<VoxelPlayerComponent> s_voxelPlayerComponentStateRegistration{ "VoxelPlayerComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    VoxelPlayerComponent::VoxelPlayerComponent()
        : _body{}
        , _hotbar{}
        , _target{}
        , _listPendingEdit{}
        , _soundQueue{}
        , _restore{}
        , _intentSlots{}
        , _startPosition{}
        , _breakProgress{ 0.0f }
        , _placeCooldown{}
        , _bHasTarget{ SW_FALSE }
        , _bBodyPlaced{ SW_FALSE }
        , _bFlushScheduled{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
    }

    VoxelPlayerComponent::~VoxelPlayerComponent() = default;

    void VoxelPlayerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bBodyPlaced = SW_FALSE;
        // 물 블록과 처음 핫바는 씬 데이터에 적힌 블록 이름입니다. 카탈로그나 이름이 틀리면 플레이어를 만들지 않고, 이유는 오류 로그에 남깁니다.
        const VoxelBlockCatalog* pCatalog = game::findSubsystem<const VoxelBlockCatalog>();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.NoVoxelBlockCatalogGameService", "[Voxel] no VoxelBlockCatalog game service - the player cannot start" );
            setCanEverTick( false );
            return;
        }
        _hotbar.initialize( *pCatalog );
        if ( applyBlockNames( *pCatalog ) == false )
        {
            setCanEverTick( false );
            return;
        }
        GameObject*                   pOwner    = getOwner();
        FirstPersonCameraComponent*   pCamera   = pOwner != nullptr ? pOwner->getComponent<FirstPersonCameraComponent>() : nullptr;
        const VoxelGameModeComponent* pGameMode = findGameMode<VoxelGameModeComponent>();
        // 자동 플레이에서는 플레이어 조종자가 폰을 조종하지 않으므로 마우스도 잠그지 않습니다. 시점은 AI 가 정하며 `setAngles` 가 조종 회전을 요청합니다.
        PawnComponent* pPawn = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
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
        _breakProgress = 0.0f;
        _bHasTarget    = SW_FALSE;
        _placeCooldown.clear();
    }

    void VoxelPlayerComponent::serializeState( StateIO& io )
    {
        io.header( VoxelPlayerComponentInternal::kStateFormat );
        float3      position    = _body.getPosition();
        VoxelHotbar hotbar      = _hotbar;
        uint8       bBodyPlaced = static_cast<uint8>( _bBodyPlaced );
        io.value( position );
        io.value( hotbar );
        io.value( bBodyPlaced );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 큰 값 · NaN 은 블록 좌표의 정수 변환을 깨뜨린다. 월드 밖이어도 안전한 값이면 받는다(떨어져 처음 위치로 돌아온다).
        if ( io.check( VoxelBody::isAcceptablePosition( position ) ) == false )
            return;
        _hotbar = hotbar;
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
        GameObject*                   pOwner          = getOwner();
        FirstPersonCameraComponent*   pCamera         = pOwner != nullptr ? pOwner->getComponent<FirstPersonCameraComponent>() : nullptr;
        const PawnComponent*          pPawn           = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
        const VoxelGameModeComponent* pGameMode       = findGameMode<VoxelGameModeComponent>();
        const VoxelBlockCatalog*      pCatalog        = game::findSubsystem<const VoxelBlockCatalog>();
        const bool                    bNotReadyToTick = pCamera == nullptr || pPawn == nullptr || pGameMode == nullptr || pCatalog == nullptr || pGameMode->isStarted() == false || context.getDeltaTime().count() <= 0.0f;
        if ( bNotReadyToTick )
            return;
        if ( _bBodyPlaced == SW_FALSE )
            initializeBody( *pGameMode );
        const GameSeconds stepTime{ MathUtil::min( context.getDeltaTime().count(), 0.1f ) }; // 긴 프레임을 자른 게임 시간
        const float32     step = stepTime.count();

        float3 wish{ 0.0f, 0.0f, 0.0f };
        bool   bJump   = false;
        bool   bSprint = false;
        bool   bBreak  = false;
        bool   bPlace  = false;
        readIntent( *pPawn, *pCatalog, wish, bJump, bSprint, bBreak, bPlace );

        const VoxelWorld& world         = pGameMode->getWorld();
        const float3&     bodyPosition  = _body.getPosition();
        const bool        bChunkPending = world.isAwaitingChunk( MathUtil::roundToIntClamped<int32>( MathUtil::floor( bodyPosition._x ) ), MathUtil::roundToIntClamped<int32>( MathUtil::floor( bodyPosition._z ) ) );
        if ( bChunkPending == false )
        {
            const bool bWasOnGround = _body.isOnGround();
            _body.step( world, wish, bJump, bSprint, step );
            if ( bWasOnGround == false && _body.isOnGround() )
                _soundQueue.queueEvent( _landSound );
        }
        // 월드 밖은 비어 있어(`VoxelWorld::isSolid`) 가장자리를 넘거나 바닥을 뚫은 몸은 여기까지 떨어진다. 처음 위치로 되돌린다.
        if ( _body.getPosition()._y < -10.0f )
            _body.setPosition( pGameMode->findSpawnPosition()._value );
        pCamera->setEyePosition( getOwner()->getManager()->getWorldOrigin().toLocal( _body.getEyePosition() ) ); // 복셀 월드는 절대 자리다

        updateTarget( *pGameMode, *pCamera );
        updateBreaking( step, *pCatalog, bBreak );
        // 버튼을 누르고 있으면 간격마다 하나씩 놓습니다. 지나간 시간을 이어서 세므로 놓기 빈도가 프레임 시간에 좌우되지 않습니다(`Countdown::updateRepeat`).
        if ( _placeCooldown.updateRepeat( stepTime, _placeInterval, bPlace ) )
            placeBlock( *pGameMode, *pCatalog );
        if ( _listPendingEdit.empty() == false || _soundQueue.isEmpty() == false )
            scheduleFlush();
    }

    bool VoxelPlayerComponent::findTarget( VoxelCoord& outBlock ) const
    {
        if ( _bHasTarget == SW_FALSE )
            return false;
        outBlock = _target._block;
        return true;
    }

    optional<float32> VoxelPlayerComponent::findControlPitch() const
    {
        const PawnComponent* const pPawn = getOwner() != nullptr ? getOwner()->getComponent<PawnComponent>() : nullptr;
        if ( pPawn == nullptr )
            return nullopt;
        return pPawn->getIntent()._controlPitch;
    }

    optional<float32> VoxelPlayerComponent::findControlYaw() const
    {
        const PawnComponent* const pPawn = getOwner() != nullptr ? getOwner()->getComponent<PawnComponent>() : nullptr;
        if ( pPawn == nullptr )
            return nullopt;
        return pPawn->getIntent()._controlYaw;
    }

    optional<PawnControllerKind> VoxelPlayerComponent::findControllerKind() const
    {
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const PawnComponent* const     pPawn    = pOwner != nullptr ? pOwner->getComponent<PawnComponent>() : nullptr;
        if ( pPawn == nullptr || pManager == nullptr )
            return nullopt;
        return ControlSystem::findControllerKind( *pManager, *pPawn );
    }

    // ------------------------------------------------------------------------------
    // 몸과 손(DuringPhysics): 자기 오브젝트를 바꾸고, 월드는 읽기만 합니다.
    // ------------------------------------------------------------------------------
    void VoxelPlayerComponent::initializeBody( const VoxelGameModeComponent& gameMode )
    {
        _body.setSettings( _bodySettings );
        _startPosition = gameMode.findSpawnPosition();
        _body.setPosition( _startPosition._value );
        _bBodyPlaced                        = SW_TRUE;
        GameObject*                 pOwner  = getOwner();
        FirstPersonCameraComponent* pCamera = pOwner != nullptr ? pOwner->getComponent<FirstPersonCameraComponent>() : nullptr;
        if ( pCamera != nullptr )
            pCamera->setEyePosition( getOwner()->getManager()->getWorldOrigin().toLocal( _body.getEyePosition() ) ); // 복셀 월드는 절대 자리다
    }

    bool VoxelPlayerComponent::resolveIntentSlots( const PawnComponent& pawn )
    {
        bool bResolved             = true;
        _intentSlots._jump         = VoxelPlayerComponentInternal::resolveButton( pawn, _jumpButton, "jump", bResolved );
        _intentSlots._sprint       = VoxelPlayerComponentInternal::resolveButton( pawn, _sprintButton, "sprint", bResolved );
        _intentSlots._break        = VoxelPlayerComponentInternal::resolveButton( pawn, _breakButton, "break", bResolved );
        _intentSlots._place        = VoxelPlayerComponentInternal::resolveButton( pawn, _placeButton, "place", bResolved );
        _intentSlots._hotbarScroll = pawn.findAnalog( _hotbarScrollAnalog );
        if ( _intentSlots._hotbarScroll.has_value() == false )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.HotbarScrollAnalogNot", "[Voxel] hotbar scroll analog '%#' is not in the pawn's analog list", _hotbarScrollAnalog.c_str() );
            bResolved = false;
        }
        if ( _listSlotButton.size() != static_cast<size_t>( VoxelHotbar::kSlotCount ) )
        {
            SW_LOG_ERROR_ID( "VoxelPlayer.PlayerNeedsSlotButtons", "[Voxel] the player needs %# slot buttons, has %#", VoxelHotbar::kSlotCount, static_cast<uint32>( _listSlotButton.size() ) );
            return false;
        }
        for ( int32 slotIndex = 0; slotIndex < VoxelHotbar::kSlotCount; ++slotIndex )
        {
            _intentSlots._arrSlot[slotIndex] = VoxelPlayerComponentInternal::resolveButton( pawn, _listSlotButton[static_cast<size_t>( slotIndex )], "hotbar slot", bResolved );
        }
        return bResolved;
    }

    bool VoxelPlayerComponent::applyBlockNames( const VoxelBlockCatalog& catalog )
    {
        bool bKnown = true;
        if ( const optional<VoxelBlockIndex> water = VoxelPlayerComponentInternal::findBlockOrReport( catalog, _waterBlock.key(), bKnown ) )
            _body.setWaterBlock( *water );
        for ( const CatalogKey<VoxelBlockDef>& blockID : _listStartBlock )
        {
            if ( const optional<VoxelBlockIndex> index = VoxelPlayerComponentInternal::findBlockOrReport( catalog, blockID.key(), bKnown ) )
                (void)_hotbar.addBlock( *index, 64 ); // 핫바 슬롯보다 많으면 넘친 블록은 버립니다. 슬롯 수는 핫바가 정합니다.
        }
        return bKnown;
    }

    void VoxelPlayerComponent::readIntent( const PawnComponent& pawn, const VoxelBlockCatalog& catalog, float3& outWish, bool& outJump, bool& outSprint,
                                           bool& outBreak, bool& outPlace )
    {
        // 이동 축은 조종 요(yaw)를 기준으로 합니다. 1인칭 카메라가 앞쪽 그룹에서 같은 조종 회전으로 시점을 정해 두었습니다. 위아래 축은 쓰지 않으며, 물에서는 점프가 헤엄이 됩니다.
        const ControlIntent& intent = pawn.getIntent();
        const float3         move   = intent.computeWorldMove();
        outWish                     = float3{ move._x, 0.0f, move._z };
        outJump                     = pawn.isButtonDown( _intentSlots._jump );
        outSprint                   = pawn.isButtonDown( _intentSlots._sprint );
        outBreak                    = pawn.isButtonDown( _intentSlots._break );
        outPlace                    = pawn.isButtonDown( _intentSlots._place ); // 처음 누른 틱도 누른 것으로 봅니다. 놓기 간격은 `_placeCooldown` 이 거릅니다.

        const int32 previousSlot = _hotbar.getSelectedIndex();
        for ( int32 slotIndex = 0; slotIndex < VoxelHotbar::kSlotCount; ++slotIndex )
        {
            if ( pawn.wasButtonTriggered( _intentSlots._arrSlot[slotIndex] ) )
                _hotbar.select( slotIndex );
        }
        const float32 scroll = _intentSlots._hotbarScroll.has_value() ? intent._arrAnalog[*_intentSlots._hotbarScroll] : 0.0f;
        if ( scroll != 0.0f )
            _hotbar.selectRelative( scroll > 0.0f ? -1 : 1 );
        if ( previousSlot != _hotbar.getSelectedIndex() )
        {
            [[maybe_unused]] const VoxelBlockDef* pBlock = catalog.findBlock( _hotbar.getSelectedSlot()._block );
            SW_LOG_INFO_ID( "VoxelPlayer.SlotX", "[Voxel] slot %#: %# x%#", _hotbar.getSelectedIndex() + 1, pBlock != nullptr ? pBlock->_name.c_str() : "empty",
                            _hotbar.getSelectedSlot()._count );
        }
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
        _breakProgress += deltaTime / MathUtil::max( 0.05f, pBlock->_hardness );
        if ( _breakProgress < 1.0f )
            return;

        // 월드는 틱이 끝난 뒤 디렉터가 바꿉니다. 여기서는 손에 든 블록과 개수만 바로 바꿉니다.
        const VoxelBlockIndex drop = VoxelPlayerComponentInternal::findDrop( catalog, _target._blockIndex );
        _listPendingEdit.push_back( BlockEdit{ _target._block, kVoxelAirBlock } );
        _soundQueue.queueEvent( _breakSound );
        ++_brokenCount;
        _breakProgress = 0.0f;
        if ( drop != kVoxelAirBlock && _hotbar.addBlock( drop, 1 ) > 0 )
            SW_LOG_INFO_ID( "VoxelPlayer.HotbarFullLost", "[Voxel] hotbar is full - the %# is lost", pBlock->_name.c_str() );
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
        VoxelBlockIndex block = kVoxelAirBlock;
        if ( _hotbar.consumeSelected( block ) == false )
            return;
        _listPendingEdit.push_back( BlockEdit{ cell, block } );
        _soundQueue.queueEvent( _placeSound );
        ++_placedCount;
    }

    // ------------------------------------------------------------------------------
    // 틱이 끝난 뒤(게임 스레드)
    // ------------------------------------------------------------------------------
    void VoxelPlayerComponent::scheduleFlush()
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr || _bFlushScheduled == SW_TRUE )
            return;
        _bFlushScheduled = SW_TRUE;
        pManager->executeOrDeferPostTickOnComponent( *this, []( VoxelPlayerComponent& player )
        { player.flushPending(); } );
    }

    void VoxelPlayerComponent::flushPending()
    {
        _bFlushScheduled                   = SW_FALSE;
        GameObject*              pOwner    = getOwner();
        const GameObjectManager* pManager  = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*        pObject   = pManager != nullptr ? pManager->resolveGameObject( getGameMode() ) : nullptr;
        VoxelGameModeComponent*  pGameMode = pObject != nullptr ? pObject->getComponent<VoxelGameModeComponent>() : nullptr;
        for ( const BlockEdit& edit : _listPendingEdit )
        {
            if ( pGameMode != nullptr )
                (void)pGameMode->applyBlockEdit( edit._coord, edit._block ); // 월드 밖의 좌표는 앞에서 이미 걸러졌습니다.
        }
        _listPendingEdit.clear();
        _soundQueue.playAll();
    }
} // namespace sw
