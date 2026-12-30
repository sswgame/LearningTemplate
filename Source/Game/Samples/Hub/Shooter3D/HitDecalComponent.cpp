#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/HitDecalComponent.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 움직이는 것(캐릭터 · 손에 든 무기 · 키네마틱)을 뚫고 처음 닿는 움직이지 않는 면입니다(언리얼 WorldStatic 광선). 강체가 없는 지형 · 타일은 움직이지 않는다. */
        bool traceStaticSurface( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 reach, uint64 ignoreObjectID, vector<PhysicsCastHit3D>& inoutListScratch,
                                 CharacterHitResult& outSurface )
        {
            const IPhysicsScene3D* pScene = manager.getSubsystem<ScenePhysicsSubsystem>().findScene3D();
            if ( pScene == nullptr )
                return false;
            PhysicsQueryFilter filter{ PhysicsLayerMask::makeAll() }; // 움직이는 것은 아래에서 바디 종류로 거른다
            filter._ignoreUserData = ignoreObjectID;
            inoutListScratch.clear();
            (void)pScene->raycastAll( origin, float3{ direction }.normalized(), reach, filter, inoutListScratch ); // 가까운 순서다
            for ( const PhysicsCastHit3D& hit : inoutListScratch )
            {
                const GameObject*         pObject = hit._userData != 0 ? manager.findGameObjectByID( hit._userData ) : nullptr;
                const RigidBodyComponent* pBody   = pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
                const bool                bMoving = ( pBody != nullptr && pBody->getBodyType() != PhysicsBodyType::Static ) || ( pObject != nullptr && pObject->getComponent<CharacterControllerComponent>() != nullptr );
                if ( bMoving )
                    continue;
                outSurface._pObject  = pObject;
                outSurface._body     = hit._body;
                outSurface._point    = hit._point;
                outSurface._normal   = hit._normal;
                outSurface._material = hit._material;
                outSurface._distance = hit._distance;
                outSurface._bIs2D    = false;
                return true;
            }
            return false;
        }
    } // namespace

    HitDecalComponent::HitDecalComponent( GameObject& owner )
        : Component{ owner }
        , _random{}
        , _spawnedCount{ 0 }
        , _surfaceTableRef{}
        , _listCastScratch{}
        , _hitSubscription{}
    {
        setCanEverTick( false );
    }

    void HitDecalComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _random.setSeed( _seed );
        _hitSubscription = GameObjectEvents::listen<&HitDecalComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
    }

    void HitDecalComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( build::kWithClientCode == false )
            return;
        _surfaceTableRef = SurfaceTypeCatalog::findDefault(); // 못 읽으면 `findDefault` 가 오류를 남긴다
        if ( _surfaceTableRef != nullptr && findReaction() == nullptr )
            SW_LOG_ERROR_ID( "HitDecal.ReactionMissing", "HitDecal '%#': 표면 종류 '%#' 에 몸 맞음(BodyHit) 반응 줄이 없어 맞아도 튀지 않습니다", getOwner().getName().c_str(), _surfaceType.c_str() );
    }

    const SurfaceReactionDef* HitDecalComponent::findReaction() const
    {
        const SurfaceTypeDef* pType = _surfaceTableRef != nullptr ? _surfaceTableRef->findType( _surfaceType ) : nullptr;
        return pType != nullptr ? pType->findReaction( SurfaceEvent::BodyHit, false, TagContainer{}, SurfaceContact{} ) : nullptr;
    }

    bool HitDecalComponent::tryGetSurface( const GameObjectManager& manager, const HitInfo& hit, float32 reach, uint64 ignoreObjectID, vector<PhysicsCastHit3D>& inoutListScratch,
                                           CharacterHitResult& outSurface )
    {
        if ( hit._bIs2D )
            return false;
        const bool bDirected = hit._direction.getLengthSquared() > MathUtil::kEpsilon;
        if ( bDirected && traceStaticSurface( manager, hit._point, hit._direction, reach, ignoreObjectID, inoutListScratch, outSurface ) )
            return true;
        return traceStaticSurface( manager, hit._point, float3{ 0.0f, -1.0f, 0.0f }, reach, ignoreObjectID, inoutListScratch, outSurface );
    }

    void HitDecalComponent::handleHit( const HitInfo& hit )
    {
        const SurfaceReactionDef* const pReaction = findReaction(); // 없으면 까닭은 onBeginPlay 가 남겼다(전용 서버는 표를 받지 않는다)
        if ( pReaction == nullptr || hit._damage * hit._damageMultiplier < _minDamage )
            return;
        GameObject&              owner    = getOwner();
        GameObjectManager* const pManager = findMutableManager();
        CharacterHitResult       surface;
        const bool               bCanShow = pManager != nullptr && ContentRulesComponent::isBloodShown( pManager );
        if ( bCanShow == false || tryGetSurface( *pManager, hit, _reach, owner.getObjectID(), _listCastScratch, surface ) == false )
            return; // 튈 면이 닿지 않는다(허공 · 움직이는 것)
        SurfaceReactionSubsystem::PlayDesc desc;
        desc._point          = hit._point;
        desc._decalPoint     = surface._point;
        desc._normal         = surface._normal;
        desc._decalAngle     = _random.nextRange( 0.0f, MathUtil::kTwoPi );
        desc._decalScale     = _random.nextRange( _scaleMin, MathUtil::max( _scaleMin, _scaleMax ) );
        desc._effectPoolSize = _surfaceTableRef->_stepEffectPoolSize;
        if ( pManager->getSubsystem<SurfaceReactionSubsystem>().play( *pReaction, desc ) != nullptr )
            ++_spawnedCount;
    }
} // namespace sw
