#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/ArenaUnitSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Client/ArenaProjectileComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/AutoHuntComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ArenaGameModeComponent;
    class GameObjectManager;
    struct ProjectileState;

    /**
     * @class ArenaViewComponent
     * @brief 디렉터와 같은 오브젝트에 붙이는 아레나 뷰입니다. 끝난 투사체 모습은 지우지 않고 꺼 두었다가 다시 씁니다(`PrefabPool`).
     * @details 색은 메시의 머티리얼(씬이 늘 보관하는 팔레트와 기본 머티리얼)에서 만든 인스턴스를 같은 색끼리 나눠 쓴다(`MaterialTintCache`) — 색마다 머티리얼 에셋을 두면 그 에셋이
     *          처음 스폰할 때 올라오고 마지막 것이 사라질 때 내려가며 렌더 스레드의 병렬 기록과 겹친다.
     *          세운 모습은 파생이라 상태에 들지 않는다(`SpawnLifetime::Derived`).
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena View", Tooltip = "Client side of an arena: shows the projectiles and tints the units of the Arena Game Mode on the same object" )
    class ArenaViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit ArenaViewComponent( GameObject& owner );
        ~ArenaViewComponent() override;

        /** @brief 투사체 풀을 정하고 틱 그룹을 뷰의 `PostUpdate` 로 둡니다. */
        void onBeginPlay() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 모습을 모두 걷습니다. 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 넘기고, 유닛에 색을 입히고 투사체 모습을 맞춥니다. */
        void updateViews( GameObjectManager& manager, ArenaGameModeComponent& director );
        /** @brief 디렉터에 자동 사냥(`AutoHuntComponent`)이 있으면 켜기 · 끄기와 수동 조작(플레이어 폰의 이동 · 버튼)을 넘깁니다. */
        void submitInput( const GameModeInput& view, ArenaGameModeComponent& director ) const;
        /** @brief 유닛마다 종류의 색을 입힙니다(입은 색은 메시가 거른다). */
        void tintUnits( GameObjectManager& manager, const ArenaGameModeComponent& director );
        /** @brief 탄이 끝나 스스로 숨은 모습을 풀에 돌려주고, 처음 보는 탄에 모습을 세웁니다. */
        void syncProjectiles( GameObjectManager& manager, const ArenaGameModeComponent& director );
        /** @brief 탄 하나의 모습을 풀에서 꺼냅니다. 모습이 없어도 탄은 난다. */
        void showProjectile( GameObjectManager& manager, const ArenaGameModeComponent& director, const ProjectileState& projectile );

    private:
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Projectile Prefab", Tooltip = "View of one projectile (a mesh and an ArenaProjectileComponent)" )
        AssetRef<PrefabAsset> _projectilePrefab{};
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Projectile Pool Size", Tooltip = "Finished projectile views kept switched off for reuse instead of being destroyed", Min = 1 )
        uint32 _projectilePoolSize{ 0 };
        PROPERTY( Required, Category = "Look", DisplayName = "Unit Tints", Tooltip = "Multiplies the palette texture of each unit type's model (every key must be written)" )
        EnumArray<ArenaUnitType, SRGBColor> _arrUnitTint{};
        PROPERTY( Required, Category = "Look", DisplayName = "Projectile Color", Tooltip = "Colour of the projectile sphere" )
        SRGBColor _projectileTint{};

        PROPERTY( NoSave )
        uint32 _nextProjectileID; ///< 이 id 부터는 처음 보는 탄이다
        PROPERTY( NoSave )
        MaterialTintCache _tintCache;
        PROPERTY( NoSave )
        PrefabPool _projectilePool; ///< 투사체의 모습. 탄 자체는 디렉터의 시뮬레이션이다
    };

    ArenaViewComponent::ArenaViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ArenaViewComponent::updateViews, &ArenaViewComponent::submitInput>() )
        , _nextProjectileID{ 0 }
        , _tintCache{}
        , _projectilePool{ string{}, 0, SpawnLifetime::Derived }
    {
    }

    ArenaViewComponent::~ArenaViewComponent() = default;

    void ArenaViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _projectilePool = PrefabPool( _projectilePrefab.path(), _projectilePoolSize, SpawnLifetime::Derived );
    }

    void ArenaViewComponent::destroyViews( GameObjectManager& manager )
    {
        _projectilePool.destroyAll( manager );
        _nextProjectileID = 0;
    }

    void ArenaViewComponent::updateViews( GameObjectManager& manager, ArenaGameModeComponent& director )
    {
        dispatchInput( manager, director );
        tintUnits( manager, director );
        syncProjectiles( manager, director );
    }

    void ArenaViewComponent::submitInput( const GameModeInput& view, ArenaGameModeComponent& director ) const
    {
        AutoHuntComponent* const pHunt = director.getOwner().getComponent<AutoHuntComponent>();
        if ( pHunt == nullptr )
            return;
        const bool           bToggle = view.wasActionTriggered( pHunt->getToggleAction() );
        const GameObject*    pPlayer = view.getManager().resolveGameObject( director.getPlayerObject() );
        const PawnComponent* pPawn   = pPlayer != nullptr ? pPlayer->getComponent<PawnComponent>() : nullptr;
        float32              move    = 0.0f;
        bool                 bAction = false;
        if ( pPawn != nullptr )
        {
            // 읽은 차례가 기록의 칸이라 조건 없이 모두 읽는다.
            move = view.getVector2D( pPawn->getMoveAction() ).getLength();
            for ( const hashed_string& button : pPawn->getButtonNames() )
            {
                const bool bTriggered = view.wasActionTriggered( button );
                bAction               = bAction || bTriggered;
            }
        }
        pHunt->applyPlayerInput( bToggle, bAction, move );
    }

    void ArenaViewComponent::tintUnits( GameObjectManager& manager, const ArenaGameModeComponent& director )
    {
        for ( const ArenaGameModeComponent::Unit& unit : director.getUnits() )
        {
            GameObject* const    pBody = manager.resolveGameObject( unit._object );
            MeshComponent* const pMesh = pBody != nullptr ? pBody->getComponent<MeshComponent>() : nullptr;
            if ( pMesh != nullptr )
                (void)_tintCache.apply( *pMesh, _arrUnitTint[unit._type] ); // 아직 머티리얼이 없으면 다음 프레임에 다시 건다
        }
    }

    void ArenaViewComponent::syncProjectiles( GameObjectManager& manager, const ArenaGameModeComponent& director )
    {
        // 다 쓴 모습은 틱에서 스스로 숨는다(`ArenaProjectileComponent::isFinished`). 끄기는 구조 변경이라 여기(틱 밖)서 풀에 돌려주고, 새 탄이 다시 쓴다.
        _projectilePool.releaseIf( manager, []( const GameObject& object )
        {
            const ArenaProjectileComponent* pView = object.getComponent<ArenaProjectileComponent>();
            return pView == nullptr || pView->isFinished();
        } );
        uint32 nextProjectileID = _nextProjectileID;
        for ( const ProjectileState& projectile : director.getProjectiles() )
        {
            if ( projectile._id < _nextProjectileID )
                continue;
            nextProjectileID = MathUtil::max( nextProjectileID, projectile._id + 1 );
            showProjectile( manager, director, projectile );
        }
        _nextProjectileID = nextProjectileID;
    }

    void ArenaViewComponent::showProjectile( GameObjectManager& manager, const ArenaGameModeComponent& director, const ProjectileState& projectile )
    {
        GameObject* const               pObject = _projectilePool.acquire( manager, "ArenaProjectile" );
        ArenaProjectileComponent* const pView   = pObject != nullptr ? pObject->getComponent<ArenaProjectileComponent>() : nullptr;
        if ( pView == nullptr )
        {
            if ( pObject != nullptr )
            {
                SW_LOG_ERROR_ID( "ArenaView.ProjectilePrefabNoView", "[Arena] projectile prefab '%#' has no ArenaProjectileComponent - the shot flies unseen", _projectilePrefab.c_str() );
                _projectilePool.destroyAll( manager );
            }
            return;
        }
        MeshComponent* const pMesh = pObject->getComponent<MeshComponent>();
        if ( pMesh != nullptr )
        {
            if ( _tintCache.apply( *pMesh, _projectileTint ) == false )
                SW_LOG_ERROR_ONCE_ID( "ArenaView.ProjectileWithoutMaterial", "[Arena]: prefab '%#' has a mesh without a material - it keeps the prefab colour", _projectilePrefab.c_str() );
        }
        pView->assignProjectile( director.getOwner().getHandle(), projectile._id, projectile._position );
    }
} // namespace sw

#include "ArenaViewComponent.cpp.gen.inl"
