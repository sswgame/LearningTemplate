#include "pch.h"

#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/LocomotionWarpingComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    /** @brief 소켓 · 본 대상이 가리키는 유닛과 본(소켓이면 부모 본과 소켓 로컬)입니다. */
    struct PoseModifierComponent::SocketTargetResolution
    {
        SkeletalMeshComponent* _pTargetUnit{ nullptr };
        GameObject*            _pRigidObject{ nullptr }; ///< 강체 유닛의 소켓이면 그 오브젝트다(`_socketLocal` 이 오브젝트 원점 기준)
        SceneComponent*        _pRigidFrame{ nullptr };  ///< 컴포넌트가 기준인 강체 유닛의 소켓이면 그 컴포넌트다(`_socketLocal` 이 컴포넌트 원점 기준)
        hashed_string          _boneName{};
        BoneTransform          _socketLocal{};
        bool                   _bSocketRoot{ false };
    };

    namespace
    {
        struct PoseModifierComponentInternal
        {
            /**
             * @brief 외형 소켓 표에서 이름 @p socketName 의 켜진 소켓을 찾습니다(대체 소켓으로 풀어서). 찾으면 그 정의를 돌려주고 @p outSocketID 와 체형 보정을 더한 로컬 @p outLocal 을 채운다.
             * @details 리그의 소켓 해석기와 바깥 대상 해석이 같은 길을 쓴다. 없으면 nullptr 이고 @p outSocketID 는 무효다.
             */
            static const SocketDef* findTableSocket( const ResolvedSocketTable& table, const hashed_string& socketName, SocketID& outSocketID, float4x4& outLocal )
            {
                outSocketID           = table.resolveTarget( table.findSocket( socketName ) );
                const SocketDef* pDef = ( outSocketID != kInvalidSocketID ) ? table.findSocketDef( outSocketID ) : nullptr;
                if ( pDef == nullptr )
                    return nullptr;
                outLocal = pDef->makeLocalTransform();
                (void)table.tryComputeLocalTransform( outSocketID, outLocal ); // 켜진 소켓이라 실패하지 않는다. 실패해도 보정 없는 로컬이 남는다
                return pDef;
            }

            /**
             * @brief 씬 물리의 광선 질의를 리그의 땅 질의로 보입니다. 3D 씬, 평면 리그면 2D 씬을 씁니다(만들지 않고 있을 때만).
             * @details 리그를 가진 오브젝트 자신의 바디(히트 박스 · 래그돌 뼈 · 든 무기 — 사용자 값이 오브젝트 id)는 보지 않는다. 발 · 손 광선이 제 몸에 걸리면
             *          발이 허벅지 위로, 손이 제 가슴으로 간다(언리얼 발 IK 트레이스의 Ignore Self 와 같다).
             */
            class SceneGroundQuery final : public IRigGroundQuery
            {
            public:
                SceneGroundQuery( GameObjectManager& manager, bool bPlanar, uint64 ownerObjectID )
                    : _manager{ manager }
                    , _ownerObjectID{ ownerObjectID }
                    , _layerMask{ manager.getSubsystem<sw::ScenePhysicsSubsystem>().getGroundQueryLayerMask() }
                    , _bPlanar{ bPlanar }
                {
                }

                bool raycastGround( const float3& origin, const float3& direction, float32 maxDistance, RigGroundHit& outHit ) const override
                {
                    PhysicsQueryFilter filter{ _layerMask }; // 걸을 수 있는 세계만 — 지나가는 캐릭터 · 래그돌 · 파편에 발이 올라타지 않는다
                    filter._ignoreUserData               = _ownerObjectID;
                    const ScenePhysicsSubsystem& physics = _manager.getSubsystem<sw::ScenePhysicsSubsystem>();
                    if ( _bPlanar )
                    {
                        const IPhysicsScene2D* pScene = physics.findScene2D();
                        PhysicsCastHit2D       hit{};
                        if ( pScene == nullptr || pScene->raycast( float2{ origin._x, origin._y }, float2{ direction._x, direction._y }, maxDistance, filter, hit ) == false )
                            return false;
                        outHit._position = float3{ hit._point._x, hit._point._y, origin._z };
                        outHit._normal   = float3::fromPlanar( hit._normal );
                        return true;
                    }
                    const IPhysicsScene3D* pScene = physics.findScene3D();
                    PhysicsCastHit3D       hit{};
                    if ( pScene == nullptr || pScene->raycast( origin, direction, maxDistance, filter, hit ) == false )
                        return false;
                    outHit._position = hit._point;
                    outHit._normal   = hit._normal;
                    return true;
                }

            private:
                GameObjectManager& _manager;
                uint64             _ownerObjectID; ///< 이 사용자 값의 바디는 보지 않는다(리그를 가진 오브젝트)
                PhysicsLayerMask   _layerMask;     ///< 땅으로 보는 층(`PhysicsSettings::_listGroundQueryLayer`)
                uint8              _bPlanar : 1;
            };
        };
    } // namespace

    bool PoseModifierComponent::isAnimationActive() const
    {
        return _bRigEnabled == SW_TRUE && _instance.isInitialized();
    }

    AnimationPoseAccess PoseModifierComponent::getPoseAccess() const
    {
        const bool bWritesPose = isAnimationActive() && _instance.canWritePose();
        return bWritesPose ? AnimationPoseAccess::Writes : AnimationPoseAccess::ReadsOnly;
    }

    void PoseModifierComponent::runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& /*context*/ )
    {
        if ( phase == AnimationPhase::PostProcess )
            evaluateFrame( skeletalMesh );
    }

    void PoseModifierComponent::onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh )
    {
        _phaseTaskLink.onMeshDetached( skeletalMesh );
    }

    PoseModifierCurveSource::PoseModifierCurveSource( const PoseModifierComponent& owner )
        : _owner{ owner }
    {
    }

    float32 PoseModifierCurveSource::getCurveValue( const hashed_string& curveName ) const
    {
        // 같은 유닛의 애니메이터다. 시간 단계(같은 유닛, 앞 단계)가 이번 프레임 커브를 기록했다.
        return ( _owner._pFrameAnimator != nullptr ) ? _owner._pFrameAnimator->getCurveValue( curveName ) : 0.0f;
    }

    PoseModifierSocketResolver::PoseModifierSocketResolver( const PoseModifierComponent& owner )
        : _owner{ owner }
    {
    }

    RigSocketLookup PoseModifierSocketResolver::findSocket( const hashed_string& socketName, hashed_string& outParentBone, BoneTransform& outLocal ) const
    {
        const ResolvedSocketTable* pTable = _owner._pSocketTable;
        if ( pTable != nullptr )
        {
            SocketID         socketID = kInvalidSocketID;
            float4x4         local{};
            const SocketDef* pDef = PoseModifierComponentInternal::findTableSocket( *pTable, socketName, socketID, local );
            if ( pDef != nullptr )
            {
                const uint32 skeletalMeshIndex = pTable->getSocketUnit( socketID );
                const bool   bOwnUnit          = skeletalMeshIndex < _owner._listTableUnit.size() && _owner._phaseTaskLink.findSkeletalMesh() != nullptr &&
                                                 _owner._listTableUnit[skeletalMeshIndex] == _owner._phaseTaskLink.findSkeletalMesh()->getHandle();
                if ( bOwnUnit == false )
                    return RigSocketLookup::OtherUnit;
                // 표면 기준 소켓은 체형 보정을 더한 로컬이다(테이블이 계산해 둔다).
                outParentBone = pDef->_parent;
                outLocal      = BoneTransform::makeFromMatrix( local );
                return RigSocketLookup::OwnUnit;
            }
        }
        const SocketDef* pDef = ( _owner._ownSockets != nullptr ) ? _owner._ownSockets->findSocket( socketName ) : nullptr;
        if ( pDef == nullptr )
            return RigSocketLookup::Missing;
        outParentBone = pDef->_parent;
        outLocal      = BoneTransform::makeFromMatrix( pDef->makeLocalTransform() );
        return RigSocketLookup::OwnUnit;
    }

    PoseModifierComponent::PoseModifierComponent( GameObject& owner )
        : Component{ owner }
        , _curveSource{ *this }
        , _socketResolver{ *this }
        , _instance{}
        , _asset{}
        , _ownSockets{}
        , _listExternal{}
        , _listUnitBinding{}
        , _listObjectBinding{}
        , _listDependency{}
        , _listTableUnit{}
        , _groundQuery{}
        , _worldFromModel{ float4x4::Identity }
        , _pSocketTable{ nullptr }
        , _pGroundQueryOverride{ nullptr }
        , _pFrameAnimator{ nullptr }
        , _phaseTaskLink{}
        , _boundSkeletonID{}
        , _boundContentID{}
        , _bRigEnabled{ SW_TRUE }
        , _reserved{ 0 }
    {
        _instance.setCurveSource( &_curveSource );
    }

    PoseModifierComponent::~PoseModifierComponent()
    {
        _phaseTaskLink.unlink();
    }

    void PoseModifierComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _asset == nullptr && _rigPath.empty() == false )
            _asset = SharedAssetCache<RigAsset>::load( _rigPath );
        if ( _ownSockets == nullptr && _socketSetPath.empty() == false )
            setSocketSetPath( _socketSetPath );
        linkRig();
    }

    void PoseModifierComponent::onWorldOriginShifted( const float3& delta )
    {
        _instance.applyWorldOffset( delta );
    }

    void PoseModifierComponent::onEndPlay()
    {
        releaseDependencies();
        _phaseTaskLink.unlink();
        _instance.shutdown();
        Component::onEndPlay();
    }

    void PoseModifierComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( PoseModifierComponent, _rigPath ) )
            setRigPath( _rigPath );
        else if ( propertyName == SW_PROPERTY_NAME( PoseModifierComponent, _socketSetPath ) )
            setSocketSetPath( _socketSetPath );
        else if ( propertyName == SW_PROPERTY_NAME( PoseModifierComponent, _physicsAssetPath ) )
            setPhysicsAssetPath( _physicsAssetPath );
    }

    void PoseModifierComponent::setRigPath( string_view path )
    {
        _rigPath = string{ path };
        _asset   = _rigPath.empty() ? nullptr : SharedAssetCache<RigAsset>::load( _rigPath );
        if ( _rigPath.empty() == false && _asset == nullptr )
            SW_LOG_ERROR_ID( "PoseModifier.RigCouldNotLoaded", "Rig '%#' could not be loaded", _rigPath.c_str() );
        linkRig();
    }

    void PoseModifierComponent::setRigAsset( shared_ptr<const RigAsset> asset )
    {
        _asset = SharedAssetRef<RigAsset>{ std::move( asset ) };
        linkRig();
    }

    void PoseModifierComponent::setSocketSetPath( string_view path )
    {
        _socketSetPath = path;
        // 소켓 세트는 공유 캐시 한 길로 받는다 — `SocketSetComponent` 와 같은 객체다.
        _ownSockets = _socketSetPath.load();
        if ( _socketSetPath.empty() == false && _ownSockets == nullptr )
            SW_LOG_ERROR_ID( "PoseModifier.SocketsCouldNotLoaded", "Sockets '%#' could not be loaded for the rig", _socketSetPath.c_str() );
        linkRig();
    }

    void PoseModifierComponent::setOwnSockets( shared_ptr<const SocketSet> sockets )
    {
        _ownSockets = SharedAssetRef<SocketSet>{ std::move( sockets ) };
        linkRig();
    }

    void PoseModifierComponent::setPhysicsAssetPath( string_view path )
    {
        _physicsAssetPath = path;
        loadSharedColliders();
    }

    void PoseModifierComponent::linkUnit( const hashed_string& skeletalMeshName, SkeletalMeshComponent* pSkeletalMesh, shared_ptr<const SocketSet> sockets )
    {
        SkeletalMeshBinding binding{};
        binding._name         = skeletalMeshName;
        binding._sockets      = SharedAssetRef<SocketSet>{ std::move( sockets ) };
        binding._skeletalMesh = TComponentHandle<SkeletalMeshComponent>{ pSkeletalMesh };
        setUnitBinding( binding );
    }

    void PoseModifierComponent::linkRigidUnit( const hashed_string& skeletalMeshName, GameObject* pObject, shared_ptr<const SocketSet> sockets )
    {
        SkeletalMeshBinding binding{};
        binding._name        = skeletalMeshName;
        binding._sockets     = SharedAssetRef<SocketSet>{ std::move( sockets ) };
        binding._rigidObject = ( pObject != nullptr ) ? pObject->getHandle() : GameObjectHandle{};
        setUnitBinding( binding );
    }

    void PoseModifierComponent::linkRigidComponentUnit( const hashed_string& skeletalMeshName, SceneComponent* pFrame, shared_ptr<const SocketSet> sockets )
    {
        SkeletalMeshBinding binding{};
        binding._name       = skeletalMeshName;
        binding._sockets    = SharedAssetRef<SocketSet>{ std::move( sockets ) };
        binding._rigidFrame = TComponentHandle<SceneComponent>{ pFrame };
        setUnitBinding( binding );
    }

    void PoseModifierComponent::setUnitBinding( const SkeletalMeshBinding& binding )
    {
        SkeletalMeshBinding* const pExisting = VectorUtil::findBy<&SkeletalMeshBinding::_name>( _listUnitBinding, binding._name );
        if ( pExisting != nullptr )
            *pExisting = binding;
        else
            _listUnitBinding.push_back( binding );
        resolveExternalTargets();
    }

    void PoseModifierComponent::linkObject( const hashed_string& objectName, GameObject* pObject )
    {
        const GameObjectHandle handle    = ( pObject != nullptr ) ? pObject->getHandle() : GameObjectHandle{};
        ObjectBinding*         pExisting = VectorUtil::findBy<&ObjectBinding::_name>( _listObjectBinding, objectName );
        if ( pExisting != nullptr )
            pExisting->_object = handle;
        else
            _listObjectBinding.push_back( ObjectBinding{ objectName, handle } );
        resolveExternalTargets();
    }

    void PoseModifierComponent::setTargetPoint( const hashed_string& targetName, const float3& worldPoint, bool bActive )
    {
        const optional<uint32> targetIndex = _instance.findTargetIndex( targetName );
        if ( targetIndex.has_value() == false || *targetIndex >= _listExternal.size() )
            return;
        ExternalTarget& external = _listExternal[*targetIndex];
        external._bPointActive   = bActive ? SW_TRUE : SW_FALSE;
        if ( bActive )
            external._point = worldPoint; // 놓는 동안은 마지막 점에서 섞어 나간다
    }

    float32 PoseModifierComponent::getTargetPointWeight( const hashed_string& targetName ) const
    {
        const optional<uint32> targetIndex = _instance.findTargetIndex( targetName );
        return targetIndex.has_value() && *targetIndex < _listExternal.size() ? _listExternal[*targetIndex]._pointWeight : 0.0f;
    }

    void PoseModifierComponent::setSocketTable( const ResolvedSocketTable* pTable, const vector<SkeletalMeshComponent*>& listUnitByIndex )
    {
        _pSocketTable = pTable;
        _listTableUnit.clear();
        for ( SkeletalMeshComponent* pSkeletalMesh : listUnitByIndex )
        {
            _listTableUnit.push_back( TComponentHandle<SkeletalMeshComponent>{ pSkeletalMesh } );
        }
        linkRig();
    }

    void PoseModifierComponent::setRigEnabled( bool bEnabled )
    {
        _bRigEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        if ( bEnabled )
            _instance.reset();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty(); // 끈 프레임에 리그 없는 포즈를 한 번 다시 만든다.
    }

    void PoseModifierComponent::releaseDependencies()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr && pManager != nullptr )
        {
            for ( const TComponentHandle<SkeletalMeshComponent> handle : _listDependency )
            {
                _phaseTaskLink.findSkeletalMesh()->removeAnimationDependency( pManager->resolveComponent( handle ) );
            }
        }
        _listDependency.clear();
    }

    void PoseModifierComponent::linkRig()
    {
        // 시작 전의 세터(리그, 소켓, 유닛 등록)는 값만 적는다. 바인딩은 onBeginPlay 가 한 번에 한다(순서에 따른 가짜 오류가 없게 하려는 것이다).
        if ( hasBegunPlay() == false )
            return;
        releaseDependencies();
        _instance.shutdown();
        _listExternal.clear();
        _boneRequirement.reset();
        _boundContentID.reset();
        GameObject&                              owner         = getOwner();
        SkeletalMeshComponent*                   pSkeletalMesh = getOwner().getComponent<SkeletalMeshComponent>();
        static constexpr AnimationPhaseTaskTable kPhaseTask =
            AnimationPhaseTaskTable::make<&PoseModifierComponent::isAnimationActive, &PoseModifierComponent::getPoseAccess, &PoseModifierComponent::runAnimationPhase>()
                .withPrepare<&PoseModifierComponent::prepareFrame>()
                .withMeshDetached<&PoseModifierComponent::onAnimationMeshDetached>();
        _phaseTaskLink.link( pSkeletalMesh, kPhaseTask, *this );
        _boundSkeletonID = ( _phaseTaskLink.findSkeletalMesh() != nullptr ) ? _phaseTaskLink.findSkeletalMesh()->getSkeleton().getContentID() : IdentityToken{};
        if ( _phaseTaskLink.findSkeletalMesh() == nullptr || _asset == nullptr )
            return;
        // 데이터 스켈레톤을 아직 받지 않은 유닛(전용 서버는 외형을 입히지 않고, 외형은 시작 뒤에 입혀질 수 있다)에는 묶지 않는다 — 리그는 그 뼈를
        // 이름으로 찾으므로 암묵 스켈레톤에는 늘 실패한다. 스켈레톤이 바뀌면 프레임 준비(prepareFrame)가 다시 묶는다.
        if ( _phaseTaskLink.findSkeletalMesh()->hasDataSkeleton() == false )
            return;
        // 소켓을 이름으로 찾는 대상이 있는데 소켓 출처(외형이 풀어 준 소켓 표 · 자기 소켓 세트)가 아직 없으면 묶지 않는다 — 스켈레톤과 같은 까닭이다.
        // 외형이 시작 뒤에 입혀지면 그 사이에 묶어 "unknown socket" 을 냈다(출처가 오면 `setSocketTable` · `setOwnSockets` 가 다시 묶는다). 출처가 있는데 이름이 없으면 그때가 진짜 오류다.
        const bool bNoSocketSource = _pSocketTable == nullptr && _ownSockets == nullptr;
        if ( needsSockets() && bNoSocketSource )
            return;

        const string label = _rigPath.empty() ? string{ owner.getName().c_str() } : _rigPath.path();
        if ( _instance.initialize( _asset.snapshot(), _phaseTaskLink.findSkeletalMesh()->getSkeleton(), &_socketResolver, label ) == false )
        {
            SW_LOG_ERROR_ID( "PoseModifier.RigCouldNotBound", "Rig '%#' could not be bound to '%#'", label.c_str(), owner.getName().c_str() );
            return;
        }
        _boundContentID = _asset->getContentID();
        _groundQuery.reset();
        if ( owner.getManager() != nullptr )
            _groundQuery = make_unique<PoseModifierComponentInternal::SceneGroundQuery>( *owner.getMutableManager(), _instance.getSolveSpace()._bPlanar == SW_TRUE, owner.getObjectID() );
        loadSharedColliders();
        resolveExternalTargets();
        // 리그가 읽고 쓰는 본(대상 · 노드 사슬 · 바깥 대상의 공간 본)은 본 LOD 가 빼지 않는다 — 빠지면 IK 대상이 레퍼런스 포즈로 굳는다.
        vector<uint32> listBone;
        _instance.collectBoundBones( listBone );
        for ( const ExternalTarget& external : _listExternal )
        {
            if ( external._spaceBone.has_value() )
                listBone.push_back( *external._spaceBone );
        }
        vector<hashed_string> listBoneName;
        for ( const uint32 bone : listBone )
        {
            listBoneName.push_back( _phaseTaskLink.findSkeletalMesh()->getSkeleton().getBone( bone )._name );
        }
        _boneRequirement = _phaseTaskLink.findSkeletalMesh()->requireBones( std::move( listBoneName ) );
        _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    bool PoseModifierComponent::needsSockets() const
    {
        if ( _asset == nullptr )
            return false;
        return ContainerUtil::containsIf( _asset->getTargets(), []( const RigTargetDef& target )
        { return target._type == RigTargetType::Socket && target.isExternal() == false; } );
    }

    const PoseModifierComponent::SkeletalMeshBinding* PoseModifierComponent::findUnitBinding( const hashed_string& skeletalMeshName ) const
    {
        return VectorUtil::findBy<&SkeletalMeshBinding::_name>( _listUnitBinding, skeletalMeshName );
    }

    SkeletalMeshComponent* PoseModifierComponent::findUnitByName( const hashed_string& skeletalMeshName, shared_ptr<const SocketSet>* pOutSockets ) const
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return nullptr;
        const SkeletalMeshBinding* pBinding = findUnitBinding( skeletalMeshName );
        if ( pBinding != nullptr )
        {
            if ( pOutSockets != nullptr )
                *pOutSockets = pBinding->_sockets.snapshot();
            return pManager->resolveComponent( pBinding->_skeletalMesh ); // 강체 연결이면 비어 있다
        }
        // 이름으로 찾는다. 자식(장비 부품)부터 찾고, 없으면 매니저 전체에서 찾는다.
        vector<GameObject*> listChild;
        owner.getChildren( listChild );
        GameObject* pFound = VectorUtil::findBy<&GameObject::getName>( listChild, skeletalMeshName );
        if ( pFound == nullptr )
            pFound = pManager->findGameObjectByName( skeletalMeshName );
        return ( pFound != nullptr ) ? pFound->getComponent<SkeletalMeshComponent>() : nullptr;
    }

    GameObject* PoseModifierComponent::findObjectByName( const hashed_string& objectName ) const
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return nullptr;
        const ObjectBinding* pBinding = VectorUtil::findBy<&ObjectBinding::_name>( _listObjectBinding, objectName );
        if ( pBinding != nullptr )
            return pManager->resolveGameObject( pBinding->_object );
        return pManager->findGameObjectByName( objectName );
    }

    bool PoseModifierComponent::hasCycleWith( const SkeletalMeshComponent* pUpstream ) const
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || pUpstream == nullptr )
            return false;
        // 위 유닛에서 의존을 따라 올라가다 내 유닛을 만나면 고리다.
        vector<const SkeletalMeshComponent*> listPending{ pUpstream };
        vector<const SkeletalMeshComponent*> listVisited;
        while ( listPending.empty() == false )
        {
            const SkeletalMeshComponent* pCurrent = listPending.back();
            listPending.pop_back();
            if ( pCurrent == _phaseTaskLink.findSkeletalMesh() )
                return true;
            if ( VectorUtil::addUnique( listVisited, pCurrent ) == false )
                continue;
            for ( const TComponentHandle<SkeletalMeshComponent> handle : pCurrent->getAnimationDependencies() )
            {
                const SkeletalMeshComponent* pNext = pManager->resolveComponent( handle );
                if ( pNext != nullptr )
                    listPending.push_back( pNext );
            }
        }
        return false;
    }

    bool PoseModifierComponent::tryResolveSocketTarget( const RigTargetDef& def, string_view label, SocketTargetResolution& outResolved ) const
    {
        SkeletalMeshComponent*      pTargetUnit = nullptr;
        shared_ptr<const SocketSet> sockets;
        hashed_string               boneName = def._bone;
        BoneTransform               socketLocal{};
        bool                        bSocketRoot  = false;
        const SkeletalMeshBinding*  pBinding     = ( def._skeletalMesh.empty() == false ) ? findUnitBinding( def._skeletalMesh ) : nullptr;
        GameObjectManager*          pManager     = findMutableManager();
        GameObject*                 pRigidObject = ( pBinding != nullptr && pManager != nullptr ) ? pManager->resolveGameObject( pBinding->_rigidObject ) : nullptr;
        SceneComponent*             pRigidFrame  = ( pBinding != nullptr && pManager != nullptr ) ? pManager->resolveComponent( pBinding->_rigidFrame ) : nullptr;
        if ( pRigidObject != nullptr || pRigidFrame != nullptr )
        {
            // 강체 유닛(본 없는 장비 부품)이다. 소켓만 대상이 될 수 있고 소켓 로컬은 오브젝트 원점 기준이다.
            const SocketDef* pDef = ( def._type == RigTargetType::Socket && pBinding->_sockets != nullptr ) ? pBinding->_sockets->findSocket( def._socket ) : nullptr;
            if ( pDef == nullptr )
            {
                SW_LOG_ERROR_ID( "PoseModifier.RigTargetRigidUnit", "Rig '%#': target '%#' on rigid skeletalMesh '%#' must name one of its sockets (it has no bones) - '%#' not found", label, def._name.c_str(),
                                 def._skeletalMesh.c_str(), def._socket.c_str() );
                return false;
            }
            outResolved._pRigidObject = pRigidObject;
            outResolved._pRigidFrame  = pRigidFrame;
            outResolved._socketLocal  = BoneTransform::makeFromMatrix( pDef->makeLocalTransform() );
            return true;
        }
        if ( def._skeletalMesh.empty() == false )
        {
            pTargetUnit = findUnitByName( def._skeletalMesh, &sockets );
            if ( pTargetUnit != nullptr && def._type == RigTargetType::Socket )
            {
                const SocketDef* pDef = ( sockets != nullptr ) ? sockets->findSocket( def._socket ) : nullptr;
                if ( pDef == nullptr )
                {
                    SW_LOG_ERROR_ID( "PoseModifier.RigTargetNamesSocket", "Rig '%#': target '%#' names socket '%#' but skeletalMesh '%#' has no such socket (linkUnit with its sockets)", label, def._name.c_str(),
                                     def._socket.c_str(), def._skeletalMesh.c_str() );
                    return false;
                }
                boneName    = pDef->_parent;
                socketLocal = BoneTransform::makeFromMatrix( pDef->makeLocalTransform() );
                bSocketRoot = boneName.empty();
            }
        }
        else if ( _pSocketTable != nullptr )
        {
            SocketID         socketID = kInvalidSocketID;
            float4x4         local{};
            const SocketDef* pDef              = PoseModifierComponentInternal::findTableSocket( *_pSocketTable, def._socket, socketID, local );
            const uint32     skeletalMeshIndex = ( pDef != nullptr ) ? _pSocketTable->getSocketUnit( socketID ) : MathUtil::kMaxUInt32;
            if ( skeletalMeshIndex < _listTableUnit.size() && pManager != nullptr )
                pTargetUnit = pManager->resolveComponent( _listTableUnit[skeletalMeshIndex] );
            if ( pDef != nullptr )
            {
                boneName    = pDef->_parent;
                socketLocal = BoneTransform::makeFromMatrix( local );
                bSocketRoot = boneName.empty();
            }
        }
        outResolved._pTargetUnit = pTargetUnit;
        outResolved._boneName    = boneName;
        outResolved._socketLocal = socketLocal;
        outResolved._bSocketRoot = bSocketRoot;
        return true;
    }

    void PoseModifierComponent::resolveExternalTargets()
    {
        if ( hasBegunPlay() == false )
            return;
        releaseDependencies();
        if ( _instance.isInitialized() == false || _phaseTaskLink.findSkeletalMesh() == nullptr )
            return;
        const string_view label = _rigPath.empty() ? string_view{ "(runtime rig)" } : string_view{ _rigPath };
        _listExternal.assign( _instance.getTargetCount(), ExternalTarget{} );
        for ( uint32 targetIndex = 0; targetIndex < _instance.getTargetCount(); ++targetIndex )
        {
            if ( _instance.isTargetExternal( targetIndex ) == false )
                continue;
            // 지난 연결의 값을 비운다 — 연결이 풀린 대상(무기를 내려놓음)은 프레임 준비가 값을 넣지 않으므로 옛 값이 남는다.
            _instance.setExternalTarget( targetIndex, RigTargetValue{} );
            const RigTargetDef& def      = _instance.getTargetDef( targetIndex );
            ExternalTarget&     external = _listExternal[targetIndex];
            external._socketLocal        = def._offset;
            if ( def._space.empty() == false )
            {
                const optional<uint32> spaceBone = _phaseTaskLink.findSkeletalMesh()->getSkeleton().findBoneIndex( def._space );
                if ( spaceBone.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PoseModifier.RigTargetUnknownSpace", "Rig '%#': target '%#' has unknown space bone '%#'", label, def._name.c_str(), def._space.c_str() );
                    continue;
                }
                external._spaceBone = spaceBone;
            }

            if ( def._type == RigTargetType::Point )
            {
                external._bHostPoint = SW_TRUE;
                continue;
            }

            if ( def._type == RigTargetType::Object )
            {
                GameObject* pObject = findObjectByName( def._object );
                if ( pObject == nullptr )
                    continue; // 아직 없다. linkObject 가 다시 바인딩한다.
                external._object = pObject->getHandle();
                external._bBound = SW_TRUE;
                continue;
            }

            // 다른 유닛의 본이나 소켓이다. 유닛 이름이 없으면 해석된 소켓 테이블의 다른 유닛 소켓이다.
            SocketTargetResolution resolved;
            if ( tryResolveSocketTarget( def, label, resolved ) == false )
                continue;
            if ( resolved._pRigidObject != nullptr || resolved._pRigidFrame != nullptr )
            {
                // 오브젝트 대상과 같은 길로 프레임 시작에 기록한다(오프셋 × 소켓 로컬 × 오브젝트 · 컴포넌트 월드).
                external._object      = resolved._pRigidObject != nullptr ? resolved._pRigidObject->getHandle() : GameObjectHandle{};
                external._frame       = TComponentHandle<SceneComponent>{ resolved._pRigidFrame };
                external._socketLocal = BoneTransform::makeFromMatrix( def._offset.toMatrix() * resolved._socketLocal.toMatrix() );
                external._bBound      = SW_TRUE;
                continue;
            }
            SkeletalMeshComponent* pTargetUnit = resolved._pTargetUnit;
            const hashed_string&   boneName    = resolved._boneName;
            const BoneTransform&   socketLocal = resolved._socketLocal;
            const bool             bSocketRoot = resolved._bSocketRoot;
            if ( pTargetUnit == nullptr || pTargetUnit == _phaseTaskLink.findSkeletalMesh() )
                continue; // 아직 없다. linkUnit 이 다시 바인딩한다.
            // 소켓 루트(유닛 원점 기준)는 본이 없다(-1).
            const optional<uint32> targetBone = bSocketRoot ? optional<uint32>{} : pTargetUnit->getSkeleton().findBoneIndex( boneName );
            if ( bSocketRoot == false && targetBone.has_value() == false )
            {
                SW_LOG_ERROR_ID( "PoseModifier.RigTargetNamesBone", "Rig '%#': target '%#' names bone '%#' that skeletalMesh '%#' does not have", label, def._name.c_str(), boneName.c_str(),
                                 pTargetUnit->getOwnerName().c_str() );
                continue;
            }
            external._skeletalMeshBone = targetBone;
            // 데이터 오프셋은 소켓 공간에서 먼저 적용된다(행 벡터: 오프셋 × 소켓 로컬).
            external._socketLocal  = BoneTransform::makeFromMatrix( def._offset.toMatrix() * socketLocal.toMatrix() );
            external._skeletalMesh = TComponentHandle<SkeletalMeshComponent>{ pTargetUnit };
            if ( external._spaceBone.has_value() )
            {
                external._bBound = SW_TRUE; // 프레임 시작에 기록해 자기 본에 적용한다. 의존은 등록하지 않는다.
                continue;
            }
            if ( hasCycleWith( pTargetUnit ) )
            {
                SW_LOG_ERROR_ID( "PoseModifier.RigTargetUnitWould", "Rig '%#': target '%#' on skeletalMesh '%#' would create an animation dependency cycle - the target is disabled", label, def._name.c_str(),
                                 pTargetUnit->getOwnerName().c_str() );
                continue;
            }
            _phaseTaskLink.findSkeletalMesh()->addAnimationDependency( pTargetUnit );
            _listDependency.push_back( TComponentHandle<SkeletalMeshComponent>{ pTargetUnit } );
            external._bLive  = SW_TRUE;
            external._bBound = SW_TRUE;
        }
    }

    void PoseModifierComponent::loadSharedColliders()
    {
        vector<RigSpringCollider> listCollider;
        // 물리 에셋은 래그돌과 같은 공유 캐시의 한 벌이다(사본을 읽지 않는다).
        const bool                           bWanted = _physicsAssetPath.empty() == false && _phaseTaskLink.findSkeletalMesh() != nullptr;
        const shared_ptr<const PhysicsAsset> pAsset  = bWanted ? SharedAssetCache<PhysicsAsset>::load( _physicsAssetPath ).snapshot() : nullptr;
        if ( bWanted && pAsset == nullptr )
            SW_LOG_ERROR_ID( "PoseModifier.PhysicsAssetCouldNot", "Physics asset '%#' could not be loaded for spring colliders", _physicsAssetPath.c_str() );
        if ( pAsset != nullptr )
        {
            for ( const PhysicsAssetBodyDef& body : pAsset->_listBody )
            {
                // 물리 에셋을 이 유닛의 스켈레톤과 다른 것과 짝지었다 — 그 바디만 알리고 뺀다.
                const optional<uint32> bone = _phaseTaskLink.findSkeletalMesh()->getSkeleton().findBoneIndex( body._bone );
                if ( bone.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PoseModifier.SpringColliderBoneUnknown", "Physics asset '%#': body bone '%#' is not in the skeleton - its spring colliders are skipped", _physicsAssetPath.c_str(), body._bone.c_str() );
                    continue;
                }
                for ( const PhysicsShapeDesc3D& shape : body._listShape )
                {
                    const optional<float32> coreHalfLength = shape.findCoreHalfLength();
                    if ( coreHalfLength.has_value() == false )
                        continue; // 상자, 볼록, 메시는 스프링 충돌체가 아니다.
                    RigSpringCollider collider{};
                    collider._bone   = *bone;
                    collider._radius = shape._radius;
                    collider._pointA = shape._localPosition;
                    if ( *coreHalfLength > 0.0f )
                    {
                        const float3 axis = float3::transform( float3{ 0.0f, *coreHalfLength, 0.0f }, quaternion::makeFromYawPitchRoll( shape._localRotation ) );
                        collider._shape   = RigSpringColliderShape::Capsule;
                        collider._pointA  = shape._localPosition + axis;
                        collider._pointB  = shape._localPosition - axis;
                    }
                    else
                    {
                        collider._shape = RigSpringColliderShape::Sphere;
                    }
                    listCollider.push_back( collider );
                }
            }
        }
        _instance.setSharedColliders( listCollider );
    }

    void PoseModifierComponent::prepareFrame( SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context )
    {
        if ( _bRigEnabled == SW_FALSE )
            return;
        // 리그가 핫 리로드됐거나(내용 번호가 바뀜) 유닛이 다른 스켈레톤을 받았으면(외형을 입음) 다시 묶는다.
        const bool bRigChanged      = _asset != nullptr && _asset->getContentID() != _boundContentID && skeletalMesh.hasDataSkeleton();
        const bool bSkeletonChanged = skeletalMesh.getSkeleton().getContentID() != _boundSkeletonID;
        if ( bRigChanged || bSkeletonChanged )
            linkRig();
        if ( _instance.isInitialized() == false )
            return;

        _pFrameAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        _worldFromModel = skeletalMesh.getWorldMatrix();
        // 바깥 대상이 없는 리그(대부분)는 아래 반복이 역행렬을 읽지 않으므로 풀지 않는다.
        const float4x4           modelFromWorld = _listExternal.empty() ? float4x4::Identity : _worldFromModel.inverse();
        const GameObjectManager* pManager       = findManager();
        const vector<float4x4>&  listOwnModel   = skeletalMesh.getModelSpaceTransforms(); // 지난 프레임의 최종 포즈
        for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( _listExternal.size() ); ++targetIndex )
        {
            ExternalTarget& external = _listExternal[targetIndex];
            if ( external._bHostPoint == SW_TRUE )
            {
                const float32 blendSpeed = _instance.getTargetDef( targetIndex )._trace._blendSpeed;
                const float32 goal       = external._bPointActive == SW_TRUE ? 1.0f : 0.0f;
                external._pointWeight    = blendSpeed > 0.0f ? MathUtil::moveToward( external._pointWeight, goal, blendSpeed * MathUtil::max( context._deltaSeconds, 0.0f ) ) : goal;
                RigTargetValue value{};
                if ( external._pointWeight > 0.0f )
                {
                    BoneTransform point{};
                    point._translation = external._point;
                    value._bValid      = SW_TRUE;
                    value._pose        = RigidTransform::fromMatrix( external._socketLocal.toMatrix() * point.toMatrix() * modelFromWorld ); // 대상의 translation = 접점에서 끝 본까지(발목 높이)
                    value._weight      = external._pointWeight;
                }
                _instance.setExternalTarget( targetIndex, value );
                continue;
            }
            if ( external._bBound == SW_FALSE || pManager == nullptr )
                continue;
            float4x4 targetInModel{};
            if ( external._object.isValid() || external._frame.isValid() )
            {
                const GameObject*     pObject = pManager->resolveGameObject( external._object );
                const SceneComponent* pScene  = ( pObject != nullptr ) ? pObject->getPrimarySceneComponent() : pManager->resolveComponent( external._frame );
                if ( pScene == nullptr )
                {
                    _instance.setExternalTarget( targetIndex, RigTargetValue{} );
                    continue;
                }
                targetInModel = external._socketLocal.toMatrix() * pScene->getWorldMatrix() * modelFromWorld;
            }
            else
            {
                const SkeletalMeshComponent* pTargetUnit = pManager->resolveComponent( external._skeletalMesh );
                external._pFrameUnit                     = pTargetUnit;
                if ( pTargetUnit == nullptr )
                {
                    _instance.setExternalTarget( targetIndex, RigTargetValue{} );
                    continue;
                }
                external._skeletalMeshToModel = pTargetUnit->getWorldMatrix() * modelFromWorld;
                if ( external._bLive == SW_TRUE )
                    continue; // 평가 중에 그 유닛의 이번 프레임 포즈를 읽는다
                targetInModel = external.computeUnitTargetInModel( *pTargetUnit );
            }

            RigTargetValue value{};
            value._bValid = SW_TRUE;
            value._pose   = RigidTransform::fromMatrix( targetInModel );
            if ( external._spaceBone.has_value() && *external._spaceBone < listOwnModel.size() )
            {
                // 지난 프레임의 그 본 기준으로 바꿔 두면 평가할 때 이번 프레임의 그 본에 다시 적용된다.
                value._pose         = RigidTransform::fromMatrix( listOwnModel[*external._spaceBone] ).makeRelative( value._pose );
                value._relativeBone = external._spaceBone;
            }
            _instance.setExternalTarget( targetIndex, value );
        }

        // 재생 속도 매칭이 남긴 보폭을 리그에 넣는다(지난 프레임 마무리가 잰 값). 이 조절을 모르는 노드는 그대로라 `StrideWarping` 노드만 받는다.
        const LocomotionWarpingComponent* pWarping = getOwner().getComponent<LocomotionWarpingComponent>();
        if ( pWarping != nullptr )
        {
            static const hashed_string kStrideScale( RigStrideWarpingParams::kStrideScaleControl );
            static const hashed_string kDirectionX( RigStrideWarpingParams::kDirectionXControl );
            static const hashed_string kDirectionZ( RigStrideWarpingParams::kDirectionZControl );
            const float3               direction = float3::transformVector( pWarping->getMeasuredVelocity(), _worldFromModel.inverseAffine() );
            for ( uint32 nodeIndex = 0; nodeIndex < _instance.getNodeCount(); ++nodeIndex )
            {
                RigNode& node = _instance.getNode( nodeIndex );
                (void)node.setControl( kStrideScale, pWarping->getStrideScale() );
                (void)node.setControl( kDirectionX, direction._x );
                (void)node.setControl( kDirectionZ, direction._z );
            }
        }

        RigPrepareContext prepare{};
        prepare._worldFromModel = _worldFromModel;
        prepare._deltaSeconds   = context._deltaSeconds;
        prepare._worldGravity   = PhysicsSubsystem::getConfiguredGravity();
        prepare._pGroundQuery   = ( _pGroundQueryOverride != nullptr ) ? _pGroundQueryOverride : _groundQuery.get();
        // 등급은 지난 LOD 판정의 결과다. 뷰를 받지 않은 시스템(테스트, 서버)에서는 기본값(등급 0)이라 모든 노드가 켜진다.
        prepare._lodState = skeletalMesh.getAnimationLODState();
        _instance.prepare( prepare );
    }

    float4x4 PoseModifierComponent::ExternalTarget::computeUnitTargetInModel( const SkeletalMeshComponent& unit ) const
    {
        const vector<float4x4>& listModel = unit.getModelSpaceTransforms();
        const bool              bHasBone  = _skeletalMeshBone.has_value() && *_skeletalMeshBone < listModel.size();
        const float4x4          boneModel = bHasBone ? listModel[*_skeletalMeshBone] : float4x4::Identity;
        return _socketLocal.toMatrix() * boneModel * _skeletalMeshToModel;
    }

    void PoseModifierComponent::evaluateFrame( SkeletalMeshComponent& skeletalMesh )
    {
        // 꺼졌어도 유닛은 다른 일(애니메이터)로 돌 수 있다. 그때 리그는 아무것도 하지 않는다.
        if ( _bRigEnabled == SW_FALSE || _instance.isInitialized() == false )
            return;
        // 의존을 등록한 유닛은 이 유닛보다 먼저 모든 단계를 마쳤다(최종 포즈). 그 본을 읽어 대상 값을 채운다(워커에서 하며, 그 유닛은 읽기만 한다).
        for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( _listExternal.size() ); ++targetIndex )
        {
            const ExternalTarget&        external    = _listExternal[targetIndex];
            const SkeletalMeshComponent* pTargetUnit = external._pFrameUnit;
            if ( external._bLive == SW_FALSE || pTargetUnit == nullptr )
                continue;
            RigTargetValue value{};
            value._bValid = SW_TRUE;
            value._pose   = RigidTransform::fromMatrix( external.computeUnitTargetInModel( *pTargetUnit ) );
            _instance.setExternalTarget( targetIndex, value );
        }
        _instance.evaluate( skeletalMesh.getLocalPose(), skeletalMesh.getSkeleton().getParentIndices(), _worldFromModel );
        // 포즈 구동의 보정 모프는 이름이 그리는 메시의 모프 타깃과 같으면 그 가중치에 더한다(GPU 모프 풀이 스키닝 앞에서 적용한다). 기본 포즈 단계가 비운 뒤다.
        for ( const RigNamedWeight& morph : _instance.getMorphWeights() )
        {
            const optional<uint32> targetIndex = skeletalMesh.findMorphTargetIndex( morph._name );
            if ( targetIndex.has_value() )
                skeletalMesh.addMorphWeight( *targetIndex, morph._weight );
        }
    }
} // namespace sw
