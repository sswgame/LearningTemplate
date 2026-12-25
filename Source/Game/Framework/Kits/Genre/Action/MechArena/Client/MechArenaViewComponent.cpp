#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/Client/MechArenaHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/Component/MechArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MechArenaViewComponent
     * @brief `Move` 축과 액션을 디렉터에 넘기고 기체 · 탄 · HUD 를 맞춥니다. 점프 액션을 누른 채면 부유합니다.
     */
    REFLECT( Category = "MechArena", DisplayName = "Mech Arena View",
             Tooltip = "Client side of a mech arena match: sends input commands to the Mech Arena Game Mode on the same object and shows mechs, projectiles and the HUD" )
    class MechArenaViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kDownedHeightRatio = 0.4f; ///< 다운된 기체의 높이 비율
        static constexpr float32 kDecalSize         = 1.4f; ///< 도색 데칼의 가로 · 세로(m)
        static constexpr float32 kDecalDepth        = 0.4f; ///< 도색 데칼 상자의 깊이(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit MechArenaViewComponent( GameObject& owner );
        ~MechArenaViewComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 탄을 모두 걷습니다. 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 모습 · HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, MechArenaGameModeComponent& director );
        void submitInput( const GameModeInput& input, MechArenaGameModeComponent& director ) const;
        void updatePilotBody( GameObjectManager& manager, const MechArenaGameModeComponent& director );
        /** @brief 플레이어 기체 몸에 도색을 입히고 데칼을 몸 윗면에 둡니다. 도색이 없거나 몸이 없으면 되돌립니다. */
        void updateLivery( GameObjectManager& manager, const MechArenaGameModeComponent& director, MeshComponent* pBody, float32 height );
        /** @brief @p pMesh 에 도색 색을 입힙니다. @p pColor 가 nullptr 이면 머티리얼 인스턴스를 뗍니다. */
        void tint( MeshComponent& mesh, const SRGBColor* pColor );
        /** @brief 탄 수만큼 모습을 꺼내고(넘치면 돌려주고) 탄 자리에 둡니다. */
        void syncProjectiles( GameObjectManager& manager, const MechArenaGameModeComponent& director );
        void updateHUD( const MechArenaGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that moves the mech (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action", Tooltip = "InputMap action held to fire the main weapon (required)" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Melee Action", Tooltip = "InputMap action of the melee combo (required)" )
        hashed_string _meleeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Special Action", Tooltip = "InputMap action of the special weapon; while destroyed it picks the next mech of the deck (required)" )
        hashed_string _specialAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dash Action", Tooltip = "InputMap action that boosts (required)" )
        hashed_string _dashAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "InputMap action that jumps and, held, hovers (required)" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Lock Action", Tooltip = "InputMap action that locks on or picks the next target (required)" )
        hashed_string _lockAction{};
        PROPERTY( Category = "Input", DisplayName = "Transform Action", Tooltip = "InputMap action that changes the mode of a mech with several modes; empty = none" )
        hashed_string _transformAction{};
        PROPERTY( Category = "Input", DisplayName = "Skill Actions", Tooltip = "InputMap actions that start the manual skills, in skill slot order (Player Skills of the game mode); empty = none" )
        vector<hashed_string> _listSkillAction{};
        PROPERTY( Category = "Input", DisplayName = "Develop Action", Tooltip = "InputMap action that develops the next mech of the development tree; empty = none" )
        hashed_string _developAction{};
        PROPERTY( Category = "Input", DisplayName = "Paint Action", Tooltip = "InputMap action that paints the next livery on the player's mech; empty = none" )
        hashed_string _paintAction{};
        PROPERTY( Category = "Scene", DisplayName = "Pilots", Tooltip = "Objects shown as the mechs, in pilot order (player, allies, enemies)" )
        vector<GameObjectHandle> _listPilotBody{};
        PROPERTY( Category = "Look", DisplayName = "Mech Height", Min = 0.1, Units = m )
        float32 _mechHeight{ 2.4f };
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Projectile Prefab", Tooltip = "View of one projectile" )
        AssetRef<PrefabAsset> _projectilePrefab{};
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Projectile Pool Size", Tooltip = "Projectile views kept switched off for reuse instead of being destroyed", Min = 1 )
        uint32 _projectilePoolSize{ 0 };

        PROPERTY( Transient )
        unique_ptr<MechArenaHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다 — 먼저 지워지면 HUD 가 스스로 뗀다)
        PROPERTY( Transient )
        PrefabPool _projectilePool;
        PROPERTY( Transient )
        vector<GameObjectHandle> _listProjectileView; ///< 꺼낸 탄 모습(판의 탄 목록 순서)
        PROPERTY( Transient )
        GameObjectHandle _decalView{}; ///< 플레이어 기체의 도색 데칼
        PROPERTY( Transient )
        string _decalPath; ///< `_decalView` 를 세운 프리팹 — 도색이 바뀌면 다시 세운다
        PROPERTY( Transient )
        MaterialTintCache _tintCache;
    };

    MechArenaViewComponent::MechArenaViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&MechArenaViewComponent::updateView, &MechArenaViewComponent::submitInput>() )
        , _hudViewModel{}
        , _projectilePool{ string{}, 0, SpawnLifetime::Derived }
        , _listProjectileView{}
        , _decalPath{}
        , _tintCache{}
    {
    }

    MechArenaViewComponent::~MechArenaViewComponent() = default;

    void MechArenaViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _projectilePool = PrefabPool( _projectilePrefab.path(), _projectilePoolSize, SpawnLifetime::Derived );
    }

    void MechArenaViewComponent::destroyViews( GameObjectManager& manager )
    {
        _projectilePool.destroyAll( manager );
        _listProjectileView.clear();
        if ( GameObject* const pDecal = manager.resolveGameObject( _decalView ) )
            pDecal->destroy();
        _decalPath.clear();
        _tintCache.clear();
    }

    void MechArenaViewComponent::updateView( GameObjectManager& manager, MechArenaGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updatePilotBody( manager, director );
        syncProjectiles( manager, director );
        updateHUD( director );
    }

    void MechArenaViewComponent::submitInput( const GameModeInput& view, MechArenaGameModeComponent& director ) const
    {
        const float2 move = view.getVector2D( _moveAction );
        MechInput    input;
        input._moveX    = move._x;
        input._moveZ    = move._y;
        input._bFire    = view.isActionDown( _fireAction ) ? SW_TRUE : SW_FALSE;
        input._bMelee   = view.wasActionTriggered( _meleeAction ) ? SW_TRUE : SW_FALSE;
        input._bSpecial = view.wasActionTriggered( _specialAction ) ? SW_TRUE : SW_FALSE;
        input._bDash    = view.wasActionTriggered( _dashAction ) ? SW_TRUE : SW_FALSE;
        input._bJump    = view.wasActionTriggered( _jumpAction ) ? SW_TRUE : SW_FALSE;
        input._bHover   = view.isActionDown( _jumpAction ) ? SW_TRUE : SW_FALSE;
        input._bLockOn  = view.wasActionTriggered( _lockAction ) ? SW_TRUE : SW_FALSE;
        if ( _transformAction.empty() == false && view.wasActionTriggered( _transformAction ) )
            input._bTransform = SW_TRUE;
        for ( size_t slot = 0; slot < _listSkillAction.size(); ++slot )
        {
            if ( view.wasActionTriggered( _listSkillAction[slot] ) )
                input._skillSlot = static_cast<int32>( slot );
        }
        // 판이 끝났거나 덱이 하나면 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        const bool bDestroyed = director.findPlayerState() == MechPilotState::Destroyed;
        if ( bDestroyed && input._bSpecial == SW_TRUE )
            (void)director.requestNextMech();
        // 트리가 없거나 포인트가 모자라면 디렉터가 거절한다 — 누름 하나에 한 번이다.
        if ( _developAction.empty() == false && view.wasActionTriggered( _developAction ) )
            (void)director.unlockNextMech();
        // 격납고가 없거나 도색 표가 비었으면 디렉터가 거절한다.
        if ( _paintAction.empty() == false && view.wasActionTriggered( _paintAction ) )
            (void)director.paintNextLivery();
        (void)director.submitPlayerInput( input );
    }

    void MechArenaViewComponent::updatePilotBody( GameObjectManager& manager, const MechArenaGameModeComponent& director )
    {
        for ( size_t index = 0; index < _listPilotBody.size(); ++index )
        {
            const int32            pilot  = static_cast<int32>( index );
            const MechPilot* const pPilot = director.getSimulation().findPilot( pilot );
            const bool             bShown = pPilot != nullptr && pPilot->getMech() != nullptr && pPilot->_state != MechPilotState::Destroyed && pPilot->_state != MechPilotState::Waiting;
            if ( bShown == false )
            {
                hideBody( manager, _listPilotBody[index] );
                if ( pilot == MechArenaGameModeComponent::kPlayer )
                    updateLivery( manager, director, nullptr, 0.0f );
                continue;
            }
            const float32        height = pPilot->_state == MechPilotState::Down ? _mechHeight * kDownedHeightRatio : _mechHeight;
            const float32        width  = pPilot->getMech()->_radius * 2.0f;
            MeshComponent* const pMesh  = placeBody( manager, _listPilotBody[index], director.getPilotPosition( pilot ) + float3( 0.0f, height * 0.5f, 0.0f ), float3( width, height, width ) );
            if ( pMesh != nullptr )
                pMesh->setLocalRotation( float3( 0.0f, OrientationUtil::computeYaw( pPilot->_forward ), 0.0f ) );
            if ( pilot == MechArenaGameModeComponent::kPlayer )
                updateLivery( manager, director, pMesh, height );
        }
    }

    void MechArenaViewComponent::tint( MeshComponent& mesh, const SRGBColor* pColor )
    {
        if ( pColor == nullptr )
            mesh.setMaterialInstance( nullptr );
        else
            (void)_tintCache.apply( mesh, *pColor ); // 머티리얼이 아직 없으면 다음 프레임에 다시 입힌다
    }

    void MechArenaViewComponent::updateLivery( GameObjectManager& manager, const MechArenaGameModeComponent& director, MeshComponent* pBody, float32 height )
    {
        const LiveryDef* const pLivery = director.findPlayerLivery();
        if ( pBody != nullptr )
            tint( *pBody, pLivery != nullptr ? &pLivery->_bodyColor : nullptr );

        const string path     = pBody != nullptr && pLivery != nullptr ? pLivery->_decalPrefab.path() : string{};
        GameObject*  pDecal   = manager.resolveGameObject( _decalView );
        const bool   bRespawn = path != _decalPath || ( path.empty() == false && pDecal == nullptr );
        if ( bRespawn )
        {
            if ( pDecal != nullptr )
                pDecal->destroy();
            pDecal     = path.empty() ? nullptr : PrefabCache::spawnInScene( manager, path, SpawnLifetime::Derived, "MechArenaLiveryDecal" );
            _decalView = pDecal != nullptr ? pDecal->getHandle() : GameObjectHandle{};
            _decalPath = path;
        }
        SceneComponent* const pRoot = pDecal != nullptr ? pDecal->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr || pBody == nullptr )
            return;
        // 윗면에 둔다 — 뒤 위에서 보는 카메라에 보이고, 상자가 얕아 바닥에 번지지 않는다.
        const float3 top = pBody->getWorldPosition() + float3( 0.0f, height * 0.5f, 0.0f );
        pRoot->setWorldTransform( DecalComponent::computeSurfaceWorld( top, float3( 0.0f, 1.0f, 0.0f ), -pBody->getLocalRotation()._y - MathUtil::kHalfPi, kDecalSize, kDecalDepth ) );
    }

    void MechArenaViewComponent::syncProjectiles( GameObjectManager& manager, const MechArenaGameModeComponent& director )
    {
        const vector<ProjectileState>& listProjectile = director.getSimulation().getProjectiles();
        while ( _listProjectileView.size() > listProjectile.size() )
        {
            _projectilePool.release( manager, _listProjectileView.back() );
            _listProjectileView.pop_back();
        }
        while ( _listProjectileView.size() < listProjectile.size() )
        {
            GameObject* const pObject = _projectilePool.acquire( manager, "MechArenaProjectile" );
            if ( pObject == nullptr )
                return; // 프리팹을 읽지 못했다(오류는 풀이 남긴다) — 탄은 보이지 않아도 난다
            _listProjectileView.push_back( pObject->getHandle() );
        }
        const LiveryDef* const pLivery = director.findPlayerLivery();
        for ( size_t index = 0; index < listProjectile.size(); ++index )
        {
            GameObject* const     pObject = manager.resolveGameObject( _listProjectileView[index] );
            SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr )
                pRoot->setWorldPosition( manager.getWorldOrigin().toLocal( AbsolutePosition{ listProjectile[index]._position } ) );
            // 무기 모델이 없어 무기 색은 플레이어가 쏜 탄에 입힌다. 모습은 돌려 쓰므로 남의 탄에서는 뗀다.
            MeshComponent* const pMesh = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            if ( pMesh != nullptr )
            {
                const bool bPlayerShot = listProjectile[index]._owner.toIndex() == MechArenaGameModeComponent::kPlayer;
                tint( *pMesh, bPlayerShot && pLivery != nullptr ? &pLivery->_weaponColor : nullptr );
            }
        }
    }

    void MechArenaViewComponent::updateHUD( const MechArenaGameModeComponent& director )
    {
        (void)ensureHUDViewModel( _hudViewModel );
        const MechPilot* const pPilot = director.getSimulation().findPilot( MechArenaGameModeComponent::kPlayer );
        if ( pPilot == nullptr )
            return;
        _hudViewModel->setPilot( director.computeHealthRatio( MechArenaGameModeComponent::kPlayer ), 1.0f - pPilot->_boost.getRatio(), director.findPlayerAmmo().value() ); // 부스트는 열이 차는 과열형이다
        _hudViewModel->setTeamGauge( director.getPlayerGauge(), director.getSimulation().getTeamGauge( MechArenaGameModeComponent::kEnemyTeam ) );
        _hudViewModel->setHints( pPilot->_boost.isOverheated(), pPilot->_state == MechPilotState::Destroyed );
        _hudViewModel->setResult( director.getMatchResult() );
    }
} // namespace sw

#include "MechArenaViewComponent.cpp.gen.inl"
