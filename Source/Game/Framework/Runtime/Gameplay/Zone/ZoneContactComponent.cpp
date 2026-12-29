#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneContactComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Environment/Surface/GroundSurfaceComponent.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneOccupantIndex.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"

namespace sw
{
    namespace
    {
        struct ZoneContactComponentInternal
        {
            static constexpr float32 kProbeLift   = 0.1f; ///< 발 조금 위에서 쏜다(바닥에 박힌 발이 바닥을 놓치지 않게)
            static constexpr float32 kWaistRatio  = 0.5f; ///< 부딪힘 광선의 높이(키의 비율)
            static constexpr float32 kCurrentDrag = 4.0f; ///< 다 잠긴 캐릭터를 흐름으로 끄는 저항(1/s)
        };
    } // namespace

    ZoneContactComponent::ZoneContactComponent( GameObject& owner )
        : Component{ owner }
        , _listSurfaceZone{}
        , _listCollision{}
        , _listContactScratch{}
        , _surfaceTypes{}
        , _collisionSubscription{}
        , _staySubscription{}
    {
    }

    void ZoneContactComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        ZoneOccupantIndex::addLayerReader( manager ); // 표면 지역의 근처 역할이 물리 층을 질의한다(`ZoneTracker::resolveRoleTargets`)
        (void)ZoneSystem::getOrCreate<ZoneContactComponent>( manager );
        _staySubscription      = manager.getSubsystem<ScenePhysicsSubsystem>().registerContactStayListener( *this, ScenePhysicsSubsystem::ContactStayListener{ &ZoneContactComponent::receiveCollisionStay, nullptr } );
        _collisionSubscription = GameObjectEvents::listen<&ZoneContactComponent::recordCollision>( *this, &GameObjectEvents::_collisionBegin );
    }

    void ZoneContactComponent::onUnregister( GameObjectManager& manager )
    {
        _staySubscription.reset();
        _collisionSubscription.reset();
        ZoneOccupantIndex::removeLayerReader( manager );
        ZoneSystem::releaseIfUnused<ZoneContactComponent>( manager );
        Component::onUnregister( manager );
    }

    void ZoneContactComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        for ( unique_ptr<SurfaceZone>& pZone : _listSurfaceZone )
        {
            if ( pManager != nullptr && pZone->_bValid == SW_TRUE )
                pZone->_tracker.exitAllOccupants( *pManager, pZone->_compiled, ActionSource{ pZone->_sourceName, GameObjectHandle{} } );
        }
        _listSurfaceZone.clear();
        Component::onEndPlay();
    }

    void ZoneContactComponent::releaseOccupants( GameObjectManager& manager )
    {
        for ( unique_ptr<SurfaceZone>& pZone : _listSurfaceZone )
        {
            if ( pZone->_bValid == SW_TRUE && pZone->_tracker.getOccupants().empty() == false )
                pZone->_tracker.exitAllOccupants( manager, pZone->_compiled, ActionSource{ pZone->_sourceName, GameObjectHandle{} } );
        }
    }

    void ZoneContactComponent::receiveCollisionStay( Component& self, const CollisionInfo& collision )
    {
        static_cast<ZoneContactComponent&>( self ).recordCollision( collision );
    }

    void ZoneContactComponent::recordCollision( const CollisionInfo& collision )
    {
        GameObject&              owner    = getOwner();
        GameObjectManager* const pManager = findMutableManager();
        const bool               bNoPair  = pManager == nullptr || collision._pOther == nullptr;
        if ( bNoPair || collision._bIs2D )
            return;
        // 닿은 상대 셰이프의 재질이 곧 표면 종류다(가시덩굴 · 전기 울타리 · 용암 바위) — 광선 표면(`SurfaceSample::tryResolveHit`)과 같은 규칙. 충격 세기는 충격량 ÷ 이 바디 질량(속도 변화)이다.
        const RigidBodyComponent* pSelfBody = owner.getComponent<RigidBodyComponent>();
        const float32             mass      = pSelfBody != nullptr ? pSelfBody->getBodyMass() : 0.0f;
        ContactRecord             contact;
        contact._type        = SurfaceSample::resolveMaterialName( *pManager, collision._otherSurface );
        contact._object      = collision._pOther->getHandle();
        contact._impactSpeed = mass > 0.0f ? collision._impulse / mass : 0.0f;
        contact._normalUp    = -collision._normal._y; // 법선은 이쪽에서 상대를 향한다 — 디딘 바닥이면 아래(-y), 위쪽 성분은 그 반대
        mergeContact( _listCollision, contact );
    }

    void ZoneContactComponent::mergeContact( vector<ContactRecord>& inoutList, const ContactRecord& contact )
    {
        // 같은 종류의 접촉은 칸마다 큰 값으로 합친다. 사건이 온 순서와 무관하게 같은 값이 나온다.
        ContactRecord* const pExisting = VectorUtil::findBy<&ContactRecord::_type>( inoutList, contact._type );
        if ( pExisting == nullptr )
        {
            inoutList.push_back( contact );
            return;
        }
        pExisting->_immersion   = MathUtil::max( pExisting->_immersion, contact._immersion );
        pExisting->_impactSpeed = MathUtil::max( pExisting->_impactSpeed, contact._impactSpeed );
        pExisting->_normalUp    = MathUtil::max( pExisting->_normalUp, contact._normalUp );
        if ( pExisting->_object.isValid() == false )
            pExisting->_object = contact._object;
    }

    float32 ZoneContactComponent::computeBodyHeight() const
    {
        const CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>();
        return pController != nullptr ? pController->getScaledCapsuleHeight() : _bodyHeight;
    }

    void ZoneContactComponent::addContact( vector<ContactRecord>& inoutList, const SurfaceTypeCatalog& table, const ContactRecord& contact )
    {
        const SurfaceTypeDef* pType = table.findType( contact._type );
        if ( pType == nullptr || pType->hasZoneProfile() == false )
            return; // 프로필이 없는 표면(돌 · 나무)은 지역이 아니다
        mergeContact( inoutList, contact );
    }

    ZoneContactComponent::SurfaceZone& ZoneContactComponent::getOrCreateSurfaceZone( const SurfaceTypeCatalog& table, const hashed_string& type )
    {
        if ( SurfaceZone* const pExisting = VectorUtil::findBy<&SurfaceZone::_type>( _listSurfaceZone, type ) )
            return *pExisting;
        unique_ptr<SurfaceZone> pZone = make_unique<SurfaceZone>();
        pZone->_type                  = type;
        StringBuilder<constant::buffer::kMax256> zoneSourceName;
        zoneSourceName.appendFormat( "surface:%#", type.c_str() );
        pZone->_sourceName                                = hashed_string( zoneSourceName.view() );
        const SurfaceTypeDef*                    pType    = table.findType( type );
        const string                             path     = pType != nullptr ? pType->_zoneProfile.path() : string{};
        shared_ptr<const ZoneProfile>            pProfile = path.empty() ? nullptr : SharedAssetCache<ZoneProfile>::load( path ).snapshot();
        StringBuilder<constant::buffer::kMax256> sourceNameBuilder;
        sourceNameBuilder.appendFormat( "%# (surface %# on '%#')", path, type.c_str(), getOwnerName().c_str() );
        const string sourceName = sourceNameBuilder.toString();
        if ( pProfile == nullptr )
            SW_LOG_ERROR_ID( "Zone.ProfileMissing", "%#: zone profile could not be read", sourceName );
        else if ( pZone->_compiled.compile( *pProfile, sourceName, GameInstanceSubsystem::findSubsystem<const AbilityCatalog>() ) )
            pZone->_bValid = SW_TRUE;
        GameObjectManager* const pManager = findMutableManager();
        if ( pZone->_bValid == SW_TRUE && pManager != nullptr )
            ZoneTracker::onZoneOpened( *pManager, pZone->_compiled );
        _listSurfaceZone.push_back( std::move( pZone ) );
        return *_listSurfaceZone.back();
    }

    void ZoneContactComponent::updateContacts( GameObjectManager& manager, float32 deltaTime )
    {
        using Internal                     = ZoneContactComponentInternal;
        GameObject&                 owner  = getOwner();
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        if ( _surfaceTypes == nullptr )
            _surfaceTypes = SurfaceTypeCatalog::findDefault(); // 처음 한 번만 받는다 — 읽지 못한 까닭은 findDefault 가 남겼고 다음 프레임에 다시 받는다
        if ( _surfaceTypes == nullptr )
            return;
        const SurfaceTypeCatalog* const     pTable      = _surfaceTypes.get(); // 이 프레임의 판 — 아래 표본 · 지역이 이 표 안을 가리킨다
        const float3                        feet        = pScene->getWorldPosition();
        const float32                       height      = computeBodyHeight();
        CharacterControllerComponent* const pController = owner.getComponent<CharacterControllerComponent>();
        vector<ContactRecord>&              listContact = _listContactScratch;
        listContact.clear();

        // 디딤: 같은 오브젝트의 켜진 발 표면 질의가 있으면 이번 프레임 표본을 먼저 읽게 해 쓰고(한 프레임에 같은 질의를 두 번 하지 않는다 — 표면 서비스는 다시 읽지 않는다), 없으면 직접 묻는다.
        SurfaceSample           ground;
        GroundSurfaceComponent* pGround = owner.getComponent<GroundSurfaceComponent>();
        pGround                         = pGround != nullptr && pGround->isActiveInHierarchy() && pGround->isPendingDestroy() == false ? pGround : nullptr;
        if ( pGround != nullptr )
            pGround->sampleGroundOnce();
        const bool bGround = pGround != nullptr ? pGround->getGroundType().empty() == false
                                                : SurfaceSample::trySampleBelow( manager, *pTable, feet + float3{ 0.0f, Internal::kProbeLift, 0.0f }, feet - float3{ 0.0f, _probeLength, 0.0f },
                                                                                 owner.getObjectID(), false, ground );
        if ( bGround )
        {
            const SurfaceSample& sample = pGround != nullptr ? pGround->getLastSample() : ground;
            ContactRecord        contact;
            contact._type                         = pGround != nullptr ? pGround->getGroundType() : sample._pType->_name; // 질의가 성공하면 종류가 늘 있다
            contact._normalUp                     = sample._normal._y;
            const GameObject* const pGroundObject = sample._objectID != 0 ? manager.findGameObjectByID( sample._objectID ) : nullptr;
            contact._object                       = pGroundObject != nullptr ? pGroundObject->getHandle() : GameObjectHandle{};
            addContact( listContact, *pTable, contact );
        }
        // 잠김: 발이 물 · 용암 호수의 수면 아래면 그 액체의 종류다. 잠긴 비율은 깊이 ÷ 키.
        float32                   depth  = 0.0f;
        const WaterBodyComponent* pWater = WaterBodyComponent::findUnderwaterAt( manager, feet, depth );
        if ( pWater != nullptr )
        {
            ContactRecord contact;
            contact._type      = pWater->getSurfaceType().empty() ? pTable->_waterType : pWater->getSurfaceType();
            contact._object    = pWater->getOwner().getHandle();
            contact._immersion = MathUtil::saturate( depth / height );
            contact._normalUp  = 1.0f;
            addContact( listContact, *pTable, contact );
        }
        // 물살: 흐르는 물에 잠긴 캐릭터는 잠긴 만큼 흐름 속도로 끌린다. 액체의 지역 프로필이 없는 강도 휩쓴다. 고인 물은 걸지 않는다(낙하 · 걷기가 그대로다).
        float3     current{};
        const bool bInWater = pWater != nullptr && pController != nullptr;
        const bool bHasFlow = bInWater && pWater->tryComputeFlowVelocity( feet._x, feet._z, current );
        if ( bHasFlow && current.getLengthSquared() > 0.0f )
        {
            PhysicsFieldSample field;
            field._flowVelocity = current;
            field._immersion    = MathUtil::saturate( depth / height );
            field._drag         = Internal::kCurrentDrag * field._immersion;
            pController->applyPhysicsField( field );
        }
        // 부딪힘: 캐릭터는 허리 높이에서 수평 네 방향으로 캡슐 밖 조금까지 본다(가상 캐릭터는 접촉 사건이 없다). 충격 세기는 그 벽으로 가는 속도다.
        if ( pController != nullptr )
        {
            const float3 waist    = feet + float3{ 0.0f, height * Internal::kWaistRatio, 0.0f };
            const float3 velocity = pController->getRequestedStepVelocity(); // 막히기 전의 속도 — 실제로 난 속도는 벽에서 0 이다
            const float3 arrDirection[4]{
                float3{ 1.0f, 0.0f,  0.0f},
                float3{-1.0f, 0.0f,  0.0f},
                float3{ 0.0f, 0.0f,  1.0f},
                float3{ 0.0f, 0.0f, -1.0f}
            };
            for ( const float3& direction : arrDirection )
            {
                CharacterHitResult hit;
                SurfaceSample      touched;
                if ( CharacterHitResult::raycast3D( manager, waist, direction, pController->getScaledCapsule()._radius + _touchDistance, PhysicsLayerMask::makeAll(), owner.getObjectID(), hit ) == false ||
                     SurfaceSample::tryResolveHit( manager, *pTable, hit, touched ) == false )
                    continue;
                ContactRecord contact;
                contact._type        = touched._pType->_name;
                contact._object      = hit._pObject != nullptr ? hit._pObject->getHandle() : GameObjectHandle{};
                contact._impactSpeed = MathUtil::max( 0.0f, -velocity.dot( hit._normal ) );
                contact._normalUp    = hit._normal._y;
                addContact( listContact, *pTable, contact );
            }
        }
        // 강체의 접촉 사건(지난 갱신 뒤).
        for ( const ContactRecord& collision : _listCollision )
        {
            addContact( listContact, *pTable, collision );
        }
        _listCollision.clear();

        // 종류마다 같은 처리 길 — 이번 프레임에 닿은 종류는 안, 아닌 종류는 나간다.
        for ( const ContactRecord& contact : listContact )
        {
            (void)getOrCreateSurfaceZone( *pTable, contact._type );
        }
        for ( unique_ptr<SurfaceZone>& pZone : _listSurfaceZone )
        {
            if ( pZone->_bValid == SW_FALSE )
                continue;
            GameObjectHandle sourceObject{};
            pZone->_tracker.beginFrame();
            for ( const ContactRecord& contact : listContact )
            {
                if ( contact._type != pZone->_type )
                    continue;
                ZoneSample sample;
                sample._position        = feet;
                sample._center          = feet;
                sample._zoneDepth01     = 1.0f; // 표면에는 가장자리가 없다
                sample._immersion       = contact._immersion;
                sample._impactSpeed     = contact._impactSpeed;
                sample._contactNormalUp = contact._normalUp;
                sourceObject            = contact._object;
                pZone->_tracker.touch( owner, sample );
            }
            const ActionSource source{ pZone->_sourceName, sourceObject };
            pZone->_tracker.dispatchOverlapEvents( manager, pZone->_compiled, source, deltaTime );
        }

        // 이펙트의 이동 제약을 컨트롤러의 이동 계수로(최솟값이라 폰 이동기와 함께 불러도 두 번 곱하지 않는다). 속박이면 걷지 않는다.
        if ( pController != nullptr )
        {
            const MovementConstraint constraint = MovementConstraint::read( owner );
            pController->applyMoveScale( constraint._bMoveBlocked == SW_TRUE ? 0.0f : constraint._speedScale );
        }
    }
} // namespace sw
