#include "pch.h"

#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"

#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/Component/NavMeshModifierComponent.h"
#include "Engine/World/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    // 기하 기여 등록 목록(`NavGeometryContribution.h`)은 읽는 쪽인 이 파일이 정의한다.
    SW_DEFINE_REGISTRY( NavGeometryContribution::getEntries, RegistrationList<const NavGeometryContribution>, RegistrationOrder::Insertion )

    namespace
    {
        /** @class NavGeometryContributorRegistry @brief 기하 기여 함수의 레지스트리(`NavGeometryContribution.h` 머리말)입니다. 정적 초기화에서 채우고 기하 모으기가 읽습니다. */
        class NavGeometryContributorRegistry : public NamedEntryRegistry<NavGeometryContribution>
        {
        public:
            /** @brief 지금까지 등록된 줄입니다(등록 순서). */
            static const vector<const NavGeometryContribution*>& getAll() { return NavGeometryContribution::getEntries().getItems(); }
        };

        struct NavGeometryCollectorInternal
        {
            /** @brief 오브젝트 하나를 베이크에 넣을지 · 영역입니다. */
            struct ObjectResult
            {
                uint8 _area{ 0 };
                bool  _bIncluded{ false };
            };

            /** @brief 강체 하나의 셰이프(배율을 곱한 사본)입니다. 충돌 에셋의 점은 사본에 들지 않고 `NavMeshGeometry::addPhysicsShape` 가 받는다. */
            struct BodyInput final : NavGeometryInput
            {
                vector<PhysicsShapeDesc3D> _listShape;
                hashed_string              _ownerName;
                float4x4                   _world;
                uint8                      _area{ 0 };

                void addTo( NavMeshGeometry& inoutGeometry ) const override
                {
                    for ( const PhysicsShapeDesc3D& shape : _listShape )
                    {
                        if ( inoutGeometry.addPhysicsShape( shape, _world, _area ) == false )
                            NavMeshGeometry::reportLeftOut( _ownerName.view(), "collider shape" );
                    }
                }
            };

            /**
             * @brief 오브젝트와 그 조상을 거슬러 올라가며 빼는 규칙 · 영역 수정자를 봅니다(가장 가까운 수정자가 이긴다).
             * @details 움직이는 것(에이전트 · 캐릭터 컨트롤러 · 스킨드 메시 · Static 이 아닌 강체)이 든 계층은 통째로 뺀다 — 베이크하는 순간 그 자리에 있던
             *          캐릭터 · 손에 든 무기가 바닥에 구멍을 내지 않게.
             */
            static ObjectResult evaluateObject( const GameObject& object, const NavMeshSurfaceComponent* pSurface, const NavMeshSettings& settings )
            {
                ObjectResult result{};
                bool         bAreaSet = false;
                for ( const GameObject* pCurrent = &object; pCurrent != nullptr; pCurrent = pCurrent->getParent() )
                {
                    const NavMeshModifierComponent* pModifier = pCurrent->getComponent<NavMeshModifierComponent>();
                    if ( pModifier != nullptr && pModifier->isActiveInHierarchy() )
                    {
                        if ( pModifier->isIgnoredFromBuild() )
                            return result;
                        if ( bAreaSet == false && pModifier->getAreaName().empty() == false )
                        {
                            bAreaSet                   = true;
                            const optional<uint8> area = settings.findAreaIndex( pModifier->getAreaName() );
                            // 모르는 영역을 보통 땅으로 구우면 막으려던 곳(물 · 용암)이 걸을 곳이 된다 — 그 기하를 굽지 않는다.
                            // 저작 검증(`NameSource = NavArea`)이 먼저 잡는다. 여기는 재베이크마다 되풀이하지 않게 영역 이름마다 한 번 남긴다.
                            if ( area.has_value() == false )
                            {
                                SW_LOG_ERROR_ONCE_FOR_ID( "SceneNavigationSubsystem.NavMeshModifierNamesUnknown", pModifier->getAreaName().view(),
                                                          "NavMesh modifier on '%#' names unknown area '%#' - its geometry is left out of the bake", pCurrent->getName().c_str(),
                                                          pModifier->getAreaName().c_str() );
                                return result;
                            }
                            result._area = *area;
                        }
                    }
                    if ( pSurface != nullptr )
                    {
                        for ( const TagID& tag : pSurface->getExcludeTags() )
                        {
                            if ( tag.isValid() && pCurrent->getTags().hasTag( tag ) )
                                return result;
                        }
                    }
                    const bool bMover = pCurrent->getComponent<NavMeshAgentComponent>() != nullptr ||
                                        pCurrent->getComponent<CharacterControllerComponent>() != nullptr ||
                                        pCurrent->getComponent<SkeletalMeshComponent>() != nullptr;
                    if ( bMover )
                        return result;
                    const RigidBodyComponent* pBody = pCurrent->getComponent<RigidBodyComponent>();
                    if ( pBody != nullptr && pBody->getBodyType() != PhysicsBodyType::Static )
                        return result;
                }
                result._bIncluded = true;
                return result;
            }

            /** @brief 오브젝트의 켜진 링크를 @p outGeometry 에 더합니다. @p pSurfaceBox 가 있으면 그 상자에 닿는 링크만 더합니다. */
            static void collectLinks( GameObject& object, const TypeInfo* pLinkType, const NavMeshSettings& settings, uint8 area, const AABB* pSurfaceBox,
                                      NavMeshGeometry& outGeometry )
            {
                object.forEachComponentOfType<NavMeshLinkComponent>( pLinkType, [&]( NavMeshLinkComponent* pLink )
                {
                    NavOffMeshLink link;
                    if ( pLink->isActiveInHierarchy() == false || pLink->tryMakeLink( settings, area, link ) == false )
                        return;
                    if ( pSurfaceBox != nullptr && link.computeBounds().intersects( *pSurfaceBox ) == false )
                        return;
                    if ( outGeometry.addOffMeshLink( link ) == false )
                        NavMeshGeometry::reportLeftOut( object.getName().view(), "off-mesh link" );
                } );
            }

            /** @brief 오브젝트에 기하를 내는 등록 종류(`NavGeometryContributorRegistry`)의 켜진 컴포넌트가 있으면 true 입니다. */
            static bool hasContribution( const GameObject& object )
            {
                bool bFound = false;
                forEachContributor( object, [&bFound]( const NavGeometryContribution&, const Component& )
                { bFound = true; } );
                return bFound;
            }

            /** @brief 등록 종류의 켜진 컴포넌트마다 기하를 더합니다. */
            static void collectContributions( const GameObject& object, uint8 area, NavMeshGeometry& outGeometry )
            {
                forEachContributor( object, [area, &outGeometry]( const NavGeometryContribution& contribution, const Component& component )
                { contribution._pContribute( component, area, outGeometry ); } );
            }

            /** @brief 등록 종류(또는 파생)의 켜진 컴포넌트마다 @p visitor 를 부릅니다. */
            template <typename TVisitor>
            static void forEachContributor( const GameObject& object, TVisitor&& visitor )
            {
                for ( const NavGeometryContribution* pContribution : NavGeometryContributorRegistry::getAll() )
                {
                    // `TypeCastUtil::castTo<Component>( Component*, 타입 )` 은 To 와 From 이 같아 검사 없이 항상 성공한다 — 등록 종류인지 타입으로 직접 거른다.
                    const TypeInfo* pContributorType = pContribution->_pGetType();
                    if ( pContributorType == nullptr )
                        continue;
                    object.forEachComponent( [&]( Component* pComponent )
                    {
                        const TypeInfo* pComponentType       = pComponent->getTypeInfo();
                        const bool      bMatchingContributor = pComponent->isActiveInHierarchy() && pComponentType != nullptr && pComponentType->isDerivedFrom( pContributorType );
                        if ( bMatchingContributor )
                            visitor( *pContribution, *pComponent );
                    } );
                }
            }

            /** @brief 표면의 경계 상자입니다. 정하지 않았으면 false 입니다. */
            [[nodiscard]] static bool tryGetSurfaceBox( const NavMeshSurfaceComponent* pSurface, AABB& outBox )
            {
                if ( pSurface == nullptr )
                    return false;
                const float3&         half   = pSurface->getBoundsHalfExtents();
                const bool            bBound = half._x > 0.0f && half._y > 0.0f && half._z > 0.0f;
                const SceneComponent* pScene = pSurface->findOwnerScene();
                if ( bBound == false || pScene == nullptr )
                    return false;
                outBox = AABB::fromCenterHalfSize( pScene->getWorldPosition(), half );
                return true;
            }
        };
    } // namespace

    AABB NavGeometryCollector::clipToSurfaceBox( const AABB& geometryBounds, const AABB& surfaceBox )
    {
        const AABB clipped{
            float3{MathUtil::max( geometryBounds._min._x, surfaceBox._min._x ), MathUtil::max( geometryBounds._min._y, surfaceBox._min._y ),
                   MathUtil::max( geometryBounds._min._z, surfaceBox._min._z )},
            float3{MathUtil::min( geometryBounds._max._x, surfaceBox._max._x ), MathUtil::min( geometryBounds._max._y, surfaceBox._max._y ),
                   MathUtil::min( geometryBounds._max._z, surfaceBox._max._z )}
        };
        return clipped.isValid() ? clipped : surfaceBox;
    }

    optional<AABB> NavGeometryCollector::findSurfaceBounds( const NavMeshSurfaceComponent* pSurface, const WorldOrigin& origin )
    {
        AABB surfaceBox{};
        if ( NavGeometryCollectorInternal::tryGetSurfaceBox( pSurface, surfaceBox ) == false )
            return nullopt;
        return origin.toAbsolute( surfaceBox ); // 기하는 절대, 표면 상자는 로컬 월드 자리다
    }

    AABB NavGeometryCollector::computeBakeBounds( const optional<AABB>& surfaceBounds, const NavMeshGeometry& geometry )
    {
        const AABB bounds = NavMeshAsset::computeBakeBounds( geometry );
        return surfaceBounds.has_value() ? clipToSurfaceBox( bounds, *surfaceBounds ) : bounds;
    }

    uint32 NavGeometryCollector::collectGeometry( const SceneIterationKey& key, GameObjectManager& manager, const NavMeshSurfaceComponent* pSurface, const NavMeshSettings& settings,
                                                  NavPendingMeshPolicy arrival, NavMeshGeometry& outGeometry )
    {
        using Internal = NavGeometryCollectorInternal;
        SW_PROFILE_SCOPE( "GT.Navigation.collectGeometry" );
        outGeometry.clear();
        outGeometry.setWorldOrigin( manager.getWorldOrigin() ); // 더하는 쪽은 모두 로컬 월드 자리를 넘긴다
        const NavGeometrySource     source     = pSurface != nullptr ? pSurface->getGeometrySource() : NavGeometrySource::Both;
        const bool                  bMeshes    = source == NavGeometrySource::RenderMeshes || source == NavGeometrySource::Both;
        const bool                  bColliders = source == NavGeometrySource::PhysicsColliders || source == NavGeometrySource::Both;
        AABB                        surfaceBox{};
        const bool                  bSurfaceBox  = Internal::tryGetSurfaceBox( pSurface, surfaceBox );
        const TypeInfo*             pMeshType    = TypeCastUtil::findStaticType<MeshComponent>();
        const TypeInfo*             pBodyType    = TypeCastUtil::findStaticType<RigidBodyComponent>();
        const TypeInfo*             pSkinnedType = TypeCastUtil::findStaticType<SkeletalMeshComponent>();
        const TypeInfo*             pLinkType    = TypeCastUtil::findStaticType<NavMeshLinkComponent>();
        uint32                      pendingMeshCount{ 0 };
        vector<INavGeometrySource*> listSource; // 오브젝트마다 비워 다시 쓴다
        manager.forEachGameObject( key, [&]( GameObject* pObject )
        {
            if ( pObject->isActiveInHierarchy() == false )
                return;
            // 링크만 가진 오브젝트는 그릴 상자가 없다 — 표면 상자 판정은 링크 위치로 따로 한다.
            AABB objectBox{};
            // 그릴 상자가 없는 오브젝트(메시 없이 물리 바디만 있는 정적 단 · 벽)는 밖이라고 단정하지 않는다. 베이크 경계가 표면 상자로 자르므로 넣어도 상자 밖 기하는 버려진다.
            // 상자 없음을 밖으로 보면 그런 바디가 내비메시에서 빠져 경로가 바디를 뚫고 지나고, 그 위의 링크 끝이 붙을 폴리곤이 없다.
            const bool bOutsideSurface = bSurfaceBox && pObject->tryGetWorldBox( objectBox ) && objectBox.intersects( surfaceBox ) == false;
            // 등록된 종류(지형)도 그릴 상자가 없을 수 있다 — 베이크 경계가 표면 상자로 자르므로 상자 밖이어도 넣는다.
            const bool bHasLink          = pObject->getComponent<NavMeshLinkComponent>() != nullptr;
            const bool bHasContribution  = Internal::hasContribution( *pObject );
            const bool bIrrelevantObject = bOutsideSurface && bHasLink == false && bHasContribution == false;
            if ( bIrrelevantObject )
                return;
            const Internal::ObjectResult result = Internal::evaluateObject( *pObject, pSurface, settings );
            if ( result._bIncluded == false )
                return;
            if ( bHasLink )
                Internal::collectLinks( *pObject, pLinkType, settings, result._area, bSurfaceBox ? &surfaceBox : nullptr, outGeometry );
            if ( bHasContribution )
                Internal::collectContributions( *pObject, result._area, outGeometry );
            if ( bOutsideSurface )
                return;
            listSource.clear();
            pObject->findInterfaces<INavGeometrySource>( listSource );
            for ( const INavGeometrySource* pSource : listSource )
            {
                if ( pSource->shouldOverrideOwnerGeometry() )
                {
                    pSource->collectNavGeometry( outGeometry, result._area );
                    return;
                }
            }
            if ( bMeshes )
            {
                pObject->forEachComponentOfType<MeshComponent>( pMeshType, [&]( MeshComponent* pMeshComponent )
                {
                    const bool bSkipMeshComponent = pMeshComponent->isActiveInHierarchy() == false || pMeshComponent->isVisible() == false ||
                                                    TypeCastUtil::castTo<SkeletalMeshComponent>( pMeshComponent, pSkinnedType ) != nullptr;
                    if ( bSkipMeshComponent )
                        return;
                    shared_ptr<Mesh> mesh = pMeshComponent->getMesh();
                    if ( mesh == nullptr && pMeshComponent->getMeshID().empty() == false )
                    {
                        const string& meshID     = pMeshComponent->getMeshID();
                        const bool    bMeshAsset = StringUtil::endsWith( meshID, MeshAssetFormat::kExtension, TextCase::IgnoreCase );
                        // 런타임은 컴포넌트의 로드(워커)를 기다리지 않는다 — 센 수를 보고 부르는 쪽이 다음 갱신에 다시 모은다(언리얼 내비 생성도 레벨 스트리밍 뒤에 다시 짓는다).
                        // 쿠킹 · 도구는 결과를 그 자리에서 쓴다(입력 해시를 같은 기하로 내야 한다) — 그 자리에서 읽는다.
                        if ( bMeshAsset && arrival == NavPendingMeshPolicy::Defer )
                        {
                            if ( pMeshComponent->isMeshLoading() )
                                ++pendingMeshCount;
                            return; // 읽는 중이면 다음 모으기에, 읽지 못했으면(로드 실패) 그리지 않는 메시라 넣지 않는다
                        }
                        mesh = bMeshAsset ? MeshCache::load( meshID, MeshCPUAccess::Keep ) : PrimitiveMeshBuilder::getOrCreatePrimitive( meshID );
                    }
                    if ( mesh == nullptr || mesh->getIndexCount() < 3 )
                        return;
                    if ( mesh->getCPUAccess() != MeshCPUAccess::Keep )
                    {
                        // 그리기용으로 읽은 메시는 CPU 정점을 놓는다 — 쥐도록 요청한다(놓았으면 파일을 다시 읽는다). 런타임은 기다리지 않고 다음 모으기에 넣는다.
                        const string& sourceID = mesh->getSourceAsset().str();
                        if ( arrival == NavPendingMeshPolicy::Defer )
                        {
                            const MeshHandle load = MeshCache::request( sourceID, MeshCPUAccess::Keep );
                            if ( load.isLoading() )
                            {
                                ++pendingMeshCount;
                                return;
                            }
                            mesh = load.get();
                        }
                        else
                        {
                            mesh = MeshCache::load( sourceID, MeshCPUAccess::Keep );
                        }
                        if ( mesh == nullptr )
                            return; // 파일을 다시 읽지 못했다(캐시가 알렸다)
                    }
                    if ( mesh->isDynamic() == false )
                    {
                        outGeometry.queueMesh( std::move( mesh ), pMeshComponent->getWorldMatrix(), result._area, pObject->getName() );
                        return;
                    }
                    // 정점을 갈아 끼우는 메시의 지금 모양은 게임 스레드만 읽는다(`Mesh::CPUView::getCurrentVertices`).
                    vector<MeshVertex> listScratchVertex;
                    const bool         bAdded = outGeometry.addTriangles( mesh->getCPUView().getCurrentVertices( listScratchVertex ), mesh->getIndices().data(), mesh->getIndexCount(), pMeshComponent->getWorldMatrix(), result._area );
                    if ( bAdded == false )
                        NavMeshGeometry::reportLeftOut( pObject->getName().view(), "render mesh" );
                } );
            }
            if ( bColliders )
            {
                pObject->forEachComponentOfType<RigidBodyComponent>( pBodyType, [&]( RigidBodyComponent* pBody )
                {
                    if ( pBody->isActiveInHierarchy() == false || pBody->getBodyType() != PhysicsBodyType::Static )
                        return;
                    float3     position{};
                    quaternion rotation{};
                    float3     scale{};
                    if ( PhysicsComponent::readWorldPose( *pBody, position, rotation, scale ) == false )
                        return; // 배율 0 — 물리도 짓지 않는 바디다
                    const shared_ptr<Internal::BodyInput> input = make_shared<Internal::BodyInput>();
                    for ( const PhysicsShapeDesc3D& shape : pBody->getShapes() )
                    {
                        input->_listShape.push_back( PhysicsComponent::makeScaledShape( shape, scale ) );
                    }
                    input->_ownerName = pObject->getName();
                    input->_world     = float4x4::makeTrs( position, rotation, float3{ 1.0f, 1.0f, 1.0f } );
                    input->_area      = result._area;
                    outGeometry.queueInput( input );
                } );
            }
        } );
        return pendingMeshCount;
    }
} // namespace sw
