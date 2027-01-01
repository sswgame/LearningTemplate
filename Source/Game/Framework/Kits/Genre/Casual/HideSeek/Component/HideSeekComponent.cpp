#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekNetSessionComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekViewComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/PaintColorComponent.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximityUtil.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HideSeekSystem final : public ComponentFrameSystem<HideSeekSystem, HideSeekComponent, &HideSeekComponent::advancePending>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "HideSeekSystem";
    };

    namespace
    {
        /** @brief 참가자가 누르는 일입니다. `HideSeekViewComponent` 가 적어 두는 비트 자리다. */
        ENUM()
        enum class HideSeekAction : uint8
        {
            Pick,
            Paint,
            Pose,
            Clone,
            Whistle,
            Place,
            SaveMap,
            LoadMap,
            Count,
        };

        struct HideSeekComponentInternal
        {
            // 버튼 이름은 공통 입력 맵의 액션 이름이다(`CommonInputActions` — 맵 파일에서 만든다). 맵 저장 · 불러오기는 호스트만 누른다.
            static constexpr auto    kArrButtonName = EnumArray<HideSeekAction, const utf8*>::makeKeyed( {
                {   HideSeekAction::Pick,    CommonInputActions::kHSPick},
                {  HideSeekAction::Paint,   CommonInputActions::kHSPaint},
                {   HideSeekAction::Pose,    CommonInputActions::kHSPose},
                {  HideSeekAction::Clone,   CommonInputActions::kHSClone},
                {HideSeekAction::Whistle, CommonInputActions::kHSWhistle},
                {  HideSeekAction::Place,   CommonInputActions::kHSPlace},
                {HideSeekAction::SaveMap, CommonInputActions::kHSSaveMap},
                {HideSeekAction::LoadMap, CommonInputActions::kHSLoadMap},
            } );
            static constexpr float32 kNoYaw         = 0.0f;
            static constexpr float32 kBrushSpacing  = 0.5f; ///< 앞 자국에서 반지름의 이 비율 안이면 더하지 않는다

            static constexpr const utf8*    kUserMapSlot = "hideseek/usermap";
            static constexpr LocalStoreSeal kUserMapSeal = LocalStoreSeal::None; ///< 읽을 때 `HideSeekUserMap` 이 개수 · 범위를 검사한다
            static constexpr const utf8*    kPropName    = "HideSeekProp";
            static constexpr float3         kRevealColor{ 1.0f, 0.6f, 0.0f }; ///< 드러난 참가자의 테두리 색

            static bool has( uint32 bits, HideSeekAction action ) { return ( bits & EnumUtil::bit<uint32>( action ) ) != 0; }

            /** @brief @p prefab 을 @p position 에 세우고 색 @p color 를 넣습니다. 지면 nullptr 입니다(까닭은 프리팹 캐시가 남긴다). */
            static GameObject* spawnPainted( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName, const float3& position, const float3& color )
            {
                GameObject* pObject = PrefabCache::spawnInScene( manager, prefab.path(), SpawnLifetime::Persistent, pName );
                if ( pObject == nullptr )
                    return nullptr;
                if ( SceneComponent* pScene = pObject->getPrimarySceneComponent() )
                    pScene->setWorldPosition( position );
                if ( PaintColorComponent* pPaint = pObject->getComponent<PaintColorComponent>() )
                    pPaint->setColor( color );
                return pObject;
            }

            static void destroyObjects( GameObjectManager& manager, vector<uint64>& inoutListID )
            {
                for ( const uint64 id : inoutListID )
                {
                    manager.destroyGameObject( manager.findGameObjectByID( id ) );
                }
                inoutListID.clear();
            }

            /** @brief 누르는 동안의 붓질입니다. 같은 자리에 같은 색을 겹쳐 쌓지 않습니다. */
            static void brush( const GameObject& player, const PawnComponent& pawn, PaintColorComponent& paint, const float3& color, float32 radius )
            {
                const SceneComponent* pScene  = player.getPrimarySceneComponent();
                const float32         bodyYaw = pScene != nullptr ? OrientationUtil::computeYawFromWorld( pScene->getWorldMatrix() ) : kNoYaw;
                PaintStroke           stroke{};
                stroke._uv     = PaintStroke::computeAimUV( pawn.getControlYaw() - bodyYaw, pawn.getControlPitch() );
                stroke._radius = radius;
                stroke._color  = color;
                if ( paint.getStrokes().empty() == false )
                {
                    const PaintStroke& last  = paint.getStrokes().back();
                    const float32      du    = stroke._uv._x - last._uv._x;
                    const float32      dv    = stroke._uv._y - last._uv._y;
                    const float32      gap   = radius * kBrushSpacing;
                    const bool         bNear = du * du + dv * dv < gap * gap;
                    if ( bNear && last._color == color )
                        return;
                }
                paint.addStroke( stroke );
            }

            static void paint( GameObject& object )
            {
                if ( PaintColorComponent* pPaint = object.getComponent<PaintColorComponent>() )
                    pPaint->applyColor();
            }
        };
    } // namespace

    HideSeekComponent::HideSeekComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void HideSeekComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &HideSeekComponent::queueStep );
    }

    void HideSeekComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<HideSeekSystem>();
    }

    void HideSeekComponent::onUnregister( GameObjectManager& manager )
    {
        Component::onUnregister( manager );
        manager.releaseFrameSystem<HideSeekSystem>();
    }

    bool HideSeekComponent::isSeeker( uint64 objectID ) const
    {
        return VectorUtil::contains( _listSeeker, objectID );
    }

    bool HideSeekComponent::isNearSeeker( const GameObject& target, float32 radius ) const
    {
        for ( const GameObject* pPlayer : _listPlayer )
        {
            if ( isSeeker( pPlayer->getObjectID() ) && TagProximityUtil::isWithin( *pPlayer, target, radius ) )
                return true;
        }
        return false;
    }

    optional<float3> HideSeekComponent::findSurfaceColor( const GameObject& object ) const
    {
        const optional<float3> position = object.findWorldPosition();
        if ( position.has_value() == false )
            return nullopt;
        optional<float3> color;
        float32          nearest = _pickRadius;
        for ( const GameObject* pSurface : _listSurface )
        {
            const optional<float3>     surface = pSurface->findWorldPosition();
            const PaintColorComponent* pPaint  = pSurface->getComponent<PaintColorComponent>();
            if ( surface.has_value() == false || pPaint == nullptr )
                continue;
            const float32 distance = float3::getHorizontalDistance( *position, *surface );
            if ( distance <= nearest )
            {
                nearest = distance;
                color   = pPaint->getColor();
            }
        }
        return color;
    }

    bool HideSeekComponent::isColorMatched( const GameObject& object ) const
    {
        const PaintColorComponent* pPaint  = object.getComponent<PaintColorComponent>();
        const optional<float3>     surface = findSurfaceColor( object );
        return pPaint != nullptr && surface.has_value() && HideSeekState::isColorMatch( pPaint->getColor(), *surface, _matchTolerance );
    }

    void HideSeekComponent::lockPose( GameObject& player, HideSeekViewComponent& avatar, int32 pose )
    {
        if ( avatar._pose == pose )
            return;
        MeshComponent* const              pMesh     = player.getComponent<MeshComponent>();
        CharacterMovementComponent* const pMovement = player.getComponent<CharacterMovementComponent>();
        if ( avatar._pose == 0 )
        {
            if ( pMesh != nullptr )
                avatar._freeScale = pMesh->getLocalScale();
            if ( pMovement != nullptr )
            {
                avatar._freeWalkSpeed   = pMovement->getWalkSpeed();
                avatar._freeSprintSpeed = pMovement->getSprintSpeed();
                avatar._freeJumpSpeed   = pMovement->getJumpSpeed();
            }
        }
        avatar._pose = pose;
        float3 scale = avatar._freeScale;
        if ( pose != 0 )
        {
            const float3& factor = avatar._listPoseScale[static_cast<size_t>( pose - 1 )];
            scale                = float3{ scale._x * factor._x, scale._y * factor._y, scale._z * factor._z };
        }
        if ( pMesh != nullptr )
            pMesh->setLocalScale( scale );
        if ( pMovement != nullptr )
        {
            const bool bFree = pose == 0;
            pMovement->setWalkSpeed( bFree ? avatar._freeWalkSpeed : 0.0f );
            pMovement->setSprintSpeed( bFree ? avatar._freeSprintSpeed : 0.0f );
            pMovement->setJumpSpeed( bFree ? avatar._freeJumpSpeed : 0.0f );
        }
    }

    void HideSeekComponent::releaseHider( GameObjectManager& manager, GameObject& player, HideSeekViewComponent& avatar )
    {
        lockPose( player, avatar, 0 );
        HideSeekComponentInternal::destroyObjects( manager, avatar._listClone );
        avatar._revealLeft = 0.0f;
    }

    void HideSeekComponent::spawnClone( GameObjectManager& manager, GameObject& hider, HideSeekViewComponent& avatar )
    {
        const bool bNotReady = _clonePrefab.path().empty() || avatar._cloneCooldownLeft > 0.0f || avatar.getCloneCount() >= _maxCloneCount;
        if ( bNotReady )
            return;
        const optional<float3>     position = hider.findWorldPosition();
        const PaintColorComponent* pPaint   = hider.getComponent<PaintColorComponent>();
        if ( position.has_value() == false || pPaint == nullptr )
            return;
        GameObject* pClone = HideSeekComponentInternal::spawnPainted( manager, _clonePrefab, kCloneObjectName, *position, pPaint->getColor() );
        if ( pClone == nullptr )
            return;
        const MeshComponent* pBody      = hider.getComponent<MeshComponent>();
        MeshComponent*       pCloneBody = pClone->getComponent<MeshComponent>();
        if ( pBody != nullptr && pCloneBody != nullptr )
            pCloneBody->setLocalScale( pBody->getLocalScale() );
        if ( PaintColorComponent* pClonePaint = pClone->getComponent<PaintColorComponent>() )
            pClonePaint->setPaint( pPaint->getBaseColor(), pPaint->getStrokes() );
        avatar._listClone.push_back( pClone->getObjectID() );
        avatar._cloneCooldownLeft = _cloneCooldown.toSecondsFloat32();
    }

    void HideSeekComponent::catchCloneHits( GameObjectManager& manager )
    {
        for ( const GameObject* pPlayer : _listPlayer )
        {
            HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>();
            if ( pAvatar == nullptr )
                continue;
            VectorUtil::removeIf( pAvatar->_listClone, [this, &manager, pPlayer]( uint64 cloneID )
            {
                GameObject* pClone = manager.findGameObjectByID( cloneID );
                if ( pClone == nullptr )
                    return true;
                const float32 radius = _catchRadius * ( isColorMatched( *pClone ) ? _blendScale : 1.0f );
                if ( isNearSeeker( *pClone, radius ) == false )
                    return false;
                manager.destroyGameObject( pClone );
                if ( isSeeker( pPlayer->getObjectID() ) == false )
                    _listSeeker.push_back( pPlayer->getObjectID() );
                return true;
            } );
        }
    }

    void HideSeekComponent::placeProp( GameObjectManager& manager, const float3& position, const float3& color )
    {
        if ( _propPrefab.path().empty() || _listPlaced.size() >= static_cast<size_t>( _maxPlacedCount ) )
            return;
        const GameObject* pProp = HideSeekComponentInternal::spawnPainted( manager, _propPrefab, HideSeekComponentInternal::kPropName, position, color );
        if ( pProp != nullptr )
            _listPlaced.push_back( pProp->getObjectID() );
    }

    void HideSeekComponent::saveUserMap( GameObjectManager& manager )
    {
        LocalStoreSubsystem* const pStore = GameInstanceSubsystem::findSubsystem<LocalStoreSubsystem>();
        const optional<float3>     origin = getOwner().findWorldPosition();
        if ( pStore == nullptr || origin.has_value() == false )
        {
            SW_LOG_WARNING_ID( "HideSeek.UserMapNoStore", "Hide and seek '%#': no local store or no position - the user map is not saved", getOwner().getName().c_str() );
            return;
        }
        HideSeekUserMap map;
        for ( const uint64 id : _listPlaced )
        {
            const GameObject*          pProp    = manager.findGameObjectByID( id );
            const PaintColorComponent* pPaint   = pProp != nullptr ? pProp->getComponent<PaintColorComponent>() : nullptr;
            const optional<float3>     position = pPaint != nullptr ? pProp->findWorldPosition() : nullopt;
            if ( position.has_value() )
                map._listProp.push_back( HideSeekUserMap::Prop{ *position - *origin, pPaint->getColor() } );
        }
        vector<uint8> bytes;
        if ( StateIO::writeBytes( map, bytes ) == false )
        {
            SW_LOG_WARNING_ID( "HideSeek.UserMapNotWritten", "Hide and seek '%#': the user map could not be serialized", getOwner().getName().c_str() );
            return;
        }
        _writingCount = static_cast<int32>( map._listProp.size() );
        LocalStoreWriteParams params{};
        params._seal     = HideSeekComponentInternal::kUserMapSeal;
        _mapWriteRequest = pStore->submitWrite( HideSeekComponentInternal::kUserMapSlot, std::move( bytes ), params,
                                                SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &HideSeekComponent::onUserMapWritten, this ) );
    }

    void HideSeekComponent::loadUserMap()
    {
        LocalStoreSubsystem* const pStore = GameInstanceSubsystem::findSubsystem<LocalStoreSubsystem>();
        if ( pStore == nullptr )
        {
            SW_LOG_WARNING_ID( "HideSeek.UserMapNoStoreToRead", "Hide and seek '%#': no local store - the user map is not loaded", getOwner().getName().c_str() );
            return;
        }
        _mapReadRequest = pStore->submitRead( HideSeekComponentInternal::kUserMapSlot, HideSeekComponentInternal::kUserMapSeal,
                                              SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &HideSeekComponent::onUserMapRead, this ) );
    }

    void HideSeekComponent::onUserMapWritten( const LocalStoreCompletion& completion )
    {
        if ( completion._result == LocalStoreResult::Ok )
            _savedCount = _writingCount;
        else
            SW_LOG_WARNING_ID( "HideSeek.UserMapSaveFailed", "Hide and seek user map '%#' could not be written", completion._slot.c_str() );
    }

    void HideSeekComponent::onUserMapRead( const LocalStoreCompletion& completion )
    {
        HideSeekUserMap map;
        const bool      bRead = completion._result == LocalStoreResult::Ok && StateIO::readBytes( completion._bytes.data(), completion._bytes.size(), map );
        if ( bRead )
            _loadedMap.emplace( std::move( map ) );
        else
            SW_LOG_WARNING_ID( "HideSeek.UserMapLoadFailed", "Hide and seek user map '%#' is missing or damaged - the placed props stay", completion._slot.c_str() );
    }

    void HideSeekComponent::applyUserMap( GameObjectManager& manager )
    {
        const optional<float3> origin = getOwner().findWorldPosition();
        if ( _loadedMap.has_value() == false || origin.has_value() == false )
            return;
        HideSeekComponentInternal::destroyObjects( manager, _listPlaced );
        for ( const HideSeekUserMap::Prop& prop : _loadedMap->_listProp )
        {
            placeProp( manager, *origin + prop._offset, prop._color );
        }
        _loadedMap.reset();
    }

    void HideSeekComponent::readInput( GameObjectManager& manager )
    {
        // 게임 시간이 멈춘 프레임은 의도가 그대로 남는다 — 조종 틱마다 한 번만 읽는다.
        const ControlSystem* pControl = manager.findFrameSystem<ControlSystem>();
        if ( pControl == nullptr || pControl->getTick() == _inputTick )
            return;
        _inputTick = pControl->getTick();
        // 조종 틱마다 쓰는 이름이라 `hashed_string` 을 한 번만 만든다.
        static const auto          s_arrButtonName = EnumArray<HideSeekAction, hashed_string>::makeEach( []( auto key )
        { return hashed_string( HideSeekComponentInternal::kArrButtonName[decltype( key )::value] ); } );
        static const hashed_string s_brushName{ CommonInputActions::kHSBrush };
        for ( const GameObject* pPlayer : _listPlayer )
        {
            HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>();
            const PawnComponent*   pPawn   = pPlayer->getComponent<PawnComponent>();
            if ( pAvatar == nullptr || pPawn == nullptr )
                continue;
            for ( const HideSeekAction action : EnumRange<HideSeekAction>{} )
            {
                if ( pPawn->wasButtonTriggered( pPawn->findButton( s_arrButtonName[action] ) ) )
                    pAvatar->_pendingActions |= EnumUtil::bit<uint32>( action );
            }
            PaintColorComponent* pPaint    = pPlayer->getComponent<PaintColorComponent>();
            const bool           bCanPaint = pPaint != nullptr && _winner == kNoTeam && isSeeker( pPlayer->getObjectID() ) == false;
            if ( bCanPaint && pPawn->getIntent().isDown( pPawn->findButton( s_brushName ) ) ) // 누르고 있는 동안 보는 쪽 몸 면을 붓칠한다
                HideSeekComponentInternal::brush( *pPlayer, *pPawn, *pPaint, pAvatar->_brush, _brushRadius );
        }
    }

    void HideSeekComponent::runActions( GameObjectManager& manager )
    {
        for ( GameObject* pPlayer : _listPlayer )
        {
            HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>();
            if ( pAvatar == nullptr || pAvatar->_pendingActions == 0 )
                continue;
            const uint32 bits        = pAvatar->_pendingActions;
            pAvatar->_pendingActions = 0;

            using Internal              = HideSeekComponentInternal;
            PaintColorComponent* pPaint = pPlayer->getComponent<PaintColorComponent>();
            // 몸을 꾸미고 복제하는 것은 숨는 사람만이다. 따기가 칠하기보다 앞이라 한 번에 누른 둘이 이어진다.
            if ( _winner == kNoTeam && isSeeker( pPlayer->getObjectID() ) == false )
            {
                const optional<float3> picked = Internal::has( bits, HideSeekAction::Pick ) ? findSurfaceColor( *pPlayer ) : nullopt;
                if ( picked.has_value() )
                    pAvatar->_brush = *picked;
                if ( Internal::has( bits, HideSeekAction::Paint ) && pPaint != nullptr )
                    pPaint->setColor( pAvatar->_brush );
                if ( Internal::has( bits, HideSeekAction::Pose ) )
                    lockPose( *pPlayer, *pAvatar, ( pAvatar->_pose + 1 ) % ( static_cast<int32>( pAvatar->_listPoseScale.size() ) + 1 ) );
                if ( Internal::has( bits, HideSeekAction::Clone ) )
                    spawnClone( manager, *pPlayer, *pAvatar );
                if ( Internal::has( bits, HideSeekAction::Whistle ) )
                    HideSeekState::startReveal( _revealTime, pAvatar->_quietElapsed, pAvatar->_revealLeft );
            }
            // 사용자 맵은 누구나 꾸민다.
            const optional<float3> position = Internal::has( bits, HideSeekAction::Place ) ? pPlayer->findWorldPosition() : nullopt;
            if ( position.has_value() )
                placeProp( manager, *position, pAvatar->_brush );
            if ( Internal::has( bits, HideSeekAction::SaveMap ) )
                saveUserMap( manager );
            if ( Internal::has( bits, HideSeekAction::LoadMap ) )
                loadUserMap();
        }
    }

    void HideSeekComponent::startRound( GameObjectManager& manager )
    {
        for ( GameObject* pPlayer : _listPlayer )
        {
            if ( HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>() )
            {
                releaseHider( manager, *pPlayer, *pAvatar );
                pAvatar->_quietElapsed      = 0.0f;
                pAvatar->_cloneCooldownLeft = 0.0f;
            }
        }
        _listSeeker.clear();
        _listPickedDecoy.clear();
        _winner           = kNoTeam;
        _wrongPickCount   = 0;
        _elapsed          = 0.0f;
        _hideElapsed      = 0.0f;
        _restElapsed      = 0.0f;
        const int32 first = HideSeekState::chooseFirstSeeker( _round, static_cast<int32>( _listPlayer.size() ) );
        _listSeeker.push_back( _listPlayer[static_cast<size_t>( first )]->getObjectID() );
        _seekerCount = 1;
    }

    void HideSeekComponent::advanceStep( GameObjectManager& manager )
    {
        const float32 step = kTickInterval.toSecondsFloat32();
        if ( _winner != kNoTeam )
        {
            if ( _round + 1 >= _roundCount )
                return;
            _restElapsed += step;
            if ( _restElapsed < _intermission.toSecondsFloat32() )
                return;
            ++_round;
            startRound( manager );
        }

        // 숨는 시간에는 잡기 · 벌점 · 찾는 시간 · 자동 휘파람이 없다.
        const bool bHiding = _hideElapsed < _hideTime.toSecondsFloat32();
        if ( bHiding )
            _hideElapsed += step;

        for ( const GameObject* pPlayer : _listPlayer )
        {
            HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>();
            const uint64           id      = pPlayer->getObjectID();
            const bool             bMatch  = isColorMatched( *pPlayer );
            if ( pAvatar != nullptr )
            {
                pAvatar->_colorMatch        = bMatch ? 1 : 0;
                pAvatar->_cloneCooldownLeft = MathUtil::max( pAvatar->_cloneCooldownLeft - step, 0.0f );
            }
            if ( isSeeker( id ) )
                continue;
            if ( pAvatar != nullptr )
            {
                // 숨는 시간에도 직접 분 휘파람은 잦아든다. 자동 휘파람까지의 시간은 찾기 시작부터 센다.
                const Duration interval = bHiding ? Duration{} : _whistleInterval;
                HideSeekState::advanceWhistle( interval, _revealTime, step, pAvatar->_quietElapsed, pAvatar->_revealLeft );
                if ( bHiding )
                    pAvatar->_quietElapsed = 0.0f;
            }
            if ( bHiding )
                continue;
            const bool bBlended = bMatch && pAvatar != nullptr && pAvatar->_pose != 0;
            if ( isNearSeeker( *pPlayer, _catchRadius * ( bBlended ? _blendScale : 1.0f ) ) )
                _listSeeker.push_back( id );
        }

        HideSeekState state;
        state._elapsed        = _elapsed;
        state._wrongPickCount = _wrongPickCount;
        if ( bHiding == false )
        {
            catchCloneHits( manager );
            for ( const GameObject* pDecoy : _listDecoy )
            {
                const uint64 id = pDecoy->getObjectID();
                if ( VectorUtil::contains( _listPickedDecoy, id ) || isNearSeeker( *pDecoy, _catchRadius ) == false )
                    continue;
                _listPickedDecoy.push_back( id );
                state.addWrongPick( _wrongPenalty.toSecondsFloat32() );
            }
        }
        // 술래가 된 사람은 자세와 복제를 거둔다.
        for ( GameObject* pPlayer : _listPlayer )
        {
            HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>();
            if ( pAvatar != nullptr && isSeeker( pPlayer->getObjectID() ) )
                releaseHider( manager, *pPlayer, *pAvatar );
        }
        // 판 밖으로 나간 술래는 목록에 남으므로 수를 견주지 않고 남은 숨는 사람을 센다.
        const bool bAllCaught = ContainerUtil::containsIf( _listPlayer, [this]( const GameObject* pPlayer )
        { return isSeeker( pPlayer->getObjectID() ) == false; } ) == false;
        if ( bHiding == false )
            state.advance( _seekTime.toSecondsFloat32(), bAllCaught, StepSeconds{ step } );
        _elapsed        = state._elapsed;
        _wrongPickCount = state._wrongPickCount;
        _winner         = state._winner;
        _seekerCount    = static_cast<int32>( _listSeeker.size() );
    }

    void HideSeekComponent::applyLooks( GameObjectManager& manager )
    {
        for ( GameObject* pSurface : _listSurface )
        {
            HideSeekComponentInternal::paint( *pSurface );
        }
        for ( const uint64 id : _listPlaced )
        {
            if ( GameObject* pProp = manager.findGameObjectByID( id ) )
                HideSeekComponentInternal::paint( *pProp );
        }
        for ( GameObject* pPlayer : _listPlayer )
        {
            HideSeekComponentInternal::paint( *pPlayer );
            HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>();
            if ( pAvatar == nullptr )
                continue;
            for ( const uint64 id : pAvatar->_listClone )
            {
                if ( GameObject* pClone = manager.findGameObjectByID( id ) )
                    HideSeekComponentInternal::paint( *pClone );
            }
            // 휘파람을 불었거나 라운드가 끝나면 자리가 드러난다.
            const int32    revealed = pAvatar->_revealLeft > 0.0f || _winner != kNoTeam ? 1 : 0;
            MeshComponent* pMesh    = pPlayer->getComponent<MeshComponent>();
            if ( revealed == pAvatar->_revealed )
                continue;
            pAvatar->_revealed = revealed;
            if ( pMesh != nullptr )
                pMesh->setHighlight( revealed != 0 ? InstanceHighlightStyle::Outline : InstanceHighlightStyle::None, HideSeekComponentInternal::kRevealColor );
        }
    }

    void HideSeekComponent::advancePending( GameObjectManager& manager )
    {
        // 소품을 갈아 끼우는 일이 먼저다 — 뒤에 모으는 미끼 목록에 지운 소품이 남지 않는다.
        applyUserMap( manager );
        TagProximityUtil::collectWithin( manager, _playerTags, getOwner(), _arenaRadius, _listPlayer );
        TagProximityUtil::collectWithin( manager, _decoyTags, getOwner(), _arenaRadius, _listDecoy );
        TagProximityUtil::collectWithin( manager, _surfaceTags, getOwner(), _arenaRadius, _listSurface );
        // 술래 차례는 오브젝트 번호 차례다.
        VectorUtil::sort( _listPlayer, []( const GameObject* pLeft, const GameObject* pRight )
        { return pLeft->getObjectID() < pRight->getObjectID(); } );
        // 서버가 따로 있는 클라이언트는 규칙을 돌리지 않고 받은 상태를 화면에만 맞춘다.
        const HideSeekNetSessionComponent* pSession = getOwner().getComponent<HideSeekNetSessionComponent>();
        if ( pSession != nullptr && pSession->isReplica() )
        {
            _pendingStepCount = 0;
            applyLooks( manager );
            return;
        }
        // 술래 하나와 숨는 사람 하나가 있어야 판이 선다.
        if ( _listPlayer.size() < 2 )
        {
            _pendingStepCount = 0;
            return;
        }
        if ( _listSeeker.empty() )
            startRound( manager );
        readInput( manager );
        if ( _pendingStepCount > 0 )
            runActions( manager );
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            advanceStep( manager );
        }
        applyLooks( manager );
    }
} // namespace sw

#include "HideSeekComponent.cpp.gen.inl"
