#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Character/CharacterDataCache.h"
#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/Fit/CharacterMeshUtil.h"
#include "Engine/Character/Hit/RagdollComponent.h"
#include "Engine/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Object/GameObject/DerivedKey.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Physics/Asset/PhysicsAsset.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/DismemberResult.h"

namespace sw
{
    namespace
    {
        struct SkeletalDismembermentComponentInternal
        {
            static constexpr uint32 kMaxHullPoint = 256; ///< 볼록 껍질 점 상한(넘으면 고르게 솎는다)

            static MeshSkinVertex toMeshSkin( const SkinInfluence& influence )
            {
                MeshSkinVertex skin;
                for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
                {
                    skin._arrJoint[slot]  = influence._arrJoint[slot];
                    skin._arrWeight[slot] = influence._arrWeight[slot];
                }
                return skin;
            }

            /** @brief 형상(인덱스)을 인덱스 없는 정점 목록으로 펼쳐 덧붙입니다(캡). 색은 흰색입니다. */
            static void appendUnindexed( const AppearanceGeometry& geometry, vector<MeshVertex>& inoutListVertex, vector<MeshSkinVertex>* pInOutListSkin )
            {
                for ( const uint32 index : geometry._listIndex )
                {
                    MeshVertex vertex{};
                    vertex._arrPosition[0] = geometry._listPosition[index]._x;
                    vertex._arrPosition[1] = geometry._listPosition[index]._y;
                    vertex._arrPosition[2] = geometry._listPosition[index]._z;
                    vertex._arrNormal[0]   = geometry._listNormal[index]._x;
                    vertex._arrNormal[1]   = geometry._listNormal[index]._y;
                    vertex._arrNormal[2]   = geometry._listNormal[index]._z;
                    vertex._arrUV[0]       = geometry._listUV[index]._x;
                    vertex._arrUV[1]       = geometry._listUV[index]._y;
                    for ( float32& channel : vertex._arrColor )
                    {
                        channel = 1.0f;
                    }
                    inoutListVertex.push_back( vertex );
                    if ( pInOutListSkin != nullptr )
                        pInOutListSkin->push_back( geometry.isSkinned() ? toMeshSkin( geometry._listSkin[index] ) : MeshSkinVertex{} );
                }
            }

            /**
             * @brief 1 단계입니다. 위치로 이은 형상(`CharacterMeshUtil::makeWeldedGeometry` — 위상: 경계 고리, 캡)과 정점마다의 영역을 구하고, @p regionIndex 영역을 잘라
             *        삼각형마다 잘렸는지와 두 캡을 냅니다. 삼각형 i 는 메시의 삼각형 i 이고, 남은 메시는 원래 정점을 쓴다.
             * @details 영역 매기기는 스켈레톤의 레퍼런스 포즈로 한다.
             */
            [[nodiscard]] static bool computeSeveredTriangles( const Mesh& mesh, const Skeleton& skeleton, const FitTables& regionTable, uint32 regionIndex,
                                                               DismemberResult& outResult )
            {
                AppearanceGeometry welded;
                CharacterMeshUtil::makeWeldedGeometry( mesh, welded );
                CharacterBoneArray bones;
                CharacterPoseUtil::makeBindBones( skeleton, bones );
                vector<uint16> listVertexRegion;
                regionTable.assignRegions( welded, bones, listVertexRegion );
                const uint16 severedRegion = static_cast<uint16>( regionIndex );
                return DismemberResult::severRegions( welded, vector_reference<const uint16>{ listVertexRegion.data(), listVertexRegion.size() },
                                                      vector_reference<const uint16>{ &severedRegion, 1 }, outResult );
            }

            /** @brief 원래 정점(이음매 그대로)을 삼각형 단위로 남은 몸과 조각으로 나눠 삼각형 목록으로 풀고, 각각의 캡을 스킨 정점으로 붙입니다. */
            static void splitByTriangle( const Mesh& mesh, const DismemberResult& result, vector<MeshVertex>& outListKeptVertex, vector<MeshSkinVertex>& outListKeptSkin,
                                         vector<MeshVertex>& outListPieceVertex, vector<MeshSkinVertex>& outListPieceSkin )
            {
                const vector<MeshVertex>&     listVertex    = mesh.getCPUView().getVertices();
                const vector<uint32>&         listIndex     = mesh.getIndices();
                const vector<MeshSkinVertex>& listSkin      = mesh.getSkinVertices();
                const uint32                  triangleCount = mesh.getIndexCount() / 3;
                for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
                {
                    const bool              bSevered       = result._listTriangleSevered[triangle] == SW_TRUE;
                    vector<MeshVertex>&     listTarget     = bSevered ? outListPieceVertex : outListKeptVertex;
                    vector<MeshSkinVertex>& listTargetSkin = bSevered ? outListPieceSkin : outListKeptSkin;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 vertexIndex = listIndex[triangle * 3 + corner];
                        listTarget.push_back( listVertex[vertexIndex] );
                        listTargetSkin.push_back( listSkin[vertexIndex] );
                    }
                }
                appendUnindexed( result._remainingCap, outListKeptVertex, &outListKeptSkin );
                appendUnindexed( result._severedCap, outListPieceVertex, &outListPieceSkin );
            }

            /**
             * @brief 원본 메시의 낮은 상세 단계(LOD 1 이상) @p lodIndex 를 단독 메시로 꺼냅니다(정점 · 인덱스 · 스킨). 같은 자르기를 그 단계에도 하려는 것이다.
             * @details 단계 정점은 LOD 0 뒤에 이어진 그릴 흐름이고 인덱스 값도 그 흐름 번호라, 단계 시작을 빼 단계 안 번호로 돌린다(`MeshLOD`).
             */
            static shared_ptr<Mesh> extractLODLevel( const Mesh& mesh, size_t lodIndex )
            {
                const MeshLOD&                lod        = mesh.getLODs()[lodIndex];
                const uint32                  vertexBase = static_cast<uint32>( mesh.getCPUView().getVertices().size() );
                const uint32                  indexBase  = mesh.getIndexCount();
                const vector<MeshVertex>&     listVertex = mesh.getCPUView().getLODVertices();
                const vector<MeshSkinVertex>& listSkin   = mesh.getLODSkinVertices();
                const vector<uint32>&         listIndex  = mesh.getLODIndices();
                const uint32                  firstLocal = lod._firstVertex - vertexBase;
                vector<MeshVertex>            listLevelVertex( listVertex.begin() + firstLocal, listVertex.begin() + firstLocal + lod._vertexCount );
                vector<MeshSkinVertex>        listLevelSkin( listSkin.begin() + firstLocal, listSkin.begin() + firstLocal + lod._vertexCount );
                vector<uint32>                listLevelIndex;
                listLevelIndex.reserve( lod._indexCount );
                for ( uint32 index = 0; index < lod._indexCount; ++index )
                {
                    listLevelIndex.push_back( listIndex[lod._firstIndex - indexBase + index] - lod._firstVertex );
                }
                shared_ptr<Mesh> level = Mesh::create( MeshCPUAccess::Keep );
                if ( level->setGeometryWithTangents( std::move( listLevelVertex ), std::move( listLevelIndex ) ) == false )
                    return nullptr;
                return level->setSkin( std::move( listLevelSkin ), mesh.getSkinBinding() ) ? level : nullptr;
            }

            /**
             * @brief 원본의 낮은 단계마다 같은 영역을 잘라 남은 몸의 단계로 만듭니다. LOD 가 바뀌는 순간 잘린 팔이 되살아나지 않게 한다(언리얼 스켈레탈 메시의 LOD 마다 같은 섹션 숨김).
             * @details 한 단계라도 자르지 못하면(그 단계 형상에서 영역을 못 찾음) 거기서 멈춘다 — 그 아래 단계를 두면 잘린 모습이 다시 붙어 보이므로, 대신 위 단계를 더 멀리까지 그린다.
             */
            static vector<MeshLODLevel> severLODLevels( const Mesh& mesh, const Skeleton& skeleton, const FitTables& regionTable, uint32 regionIndex )
            {
                vector<MeshLODLevel> listLevel;
                for ( size_t lodIndex = 0; lodIndex < mesh.getLODs().size(); ++lodIndex )
                {
                    const shared_ptr<Mesh> source = extractLODLevel( mesh, lodIndex );
                    DismemberResult        result;
                    if ( source == nullptr || computeSeveredTriangles( *source, skeleton, regionTable, regionIndex, result ) == false )
                        break;
                    vector<MeshVertex>     listKeptVertex;
                    vector<MeshSkinVertex> listKeptSkin;
                    vector<MeshVertex>     listPieceVertex;
                    vector<MeshSkinVertex> listPieceSkin;
                    splitByTriangle( *source, result, listKeptVertex, listKeptSkin, listPieceVertex, listPieceSkin );
                    // 탄젠트 · 인덱스는 LOD 0 과 같은 길(`setVertices`)로 만든다 — 캡 정점은 탄젠트가 없다.
                    shared_ptr<Mesh> kept = Mesh::create( MeshCPUAccess::Keep );
                    kept->setVertices( std::move( listKeptVertex ) );
                    MeshLODLevel level;
                    level._listVertex     = kept->getCPUView().getVertices();
                    level._listIndex      = kept->getIndices();
                    level._listSkinVertex = std::move( listKeptSkin );
                    level._error          = mesh.getLODs()[lodIndex]._error;
                    listLevel.push_back( std::move( level ) );
                }
                return listLevel;
            }

            /** @brief 떨어진 조각의 정점과 스킨입니다(바인드 자세). */
            struct SeverPieces
            {
                vector<MeshVertex>     _listVertex{};
                vector<MeshSkinVertex> _listSkin{};
            };

            /**
             * @brief @p mesh 에서 영역 하나를 뺀 새 메시를 만듭니다(남은 몸 캡 · 낮은 상세 단계 포함). 잘린 삼각형이 없으면 @p mesh 그대로이고 @p outPieces 는 비어 있습니다.
             */
            static shared_ptr<Mesh> severMesh( const shared_ptr<Mesh>& mesh, const Skeleton& skeleton, const FitTables& regionTable, uint32 regionIndex, SeverPieces& outPieces )
            {
                DismemberResult result;
                if ( computeSeveredTriangles( *mesh, skeleton, regionTable, regionIndex, result ) == false )
                    return mesh;
                vector<MeshVertex>     listKeptVertex;
                vector<MeshSkinVertex> listKeptSkin;
                splitByTriangle( *mesh, result, listKeptVertex, listKeptSkin, outPieces._listVertex, outPieces._listSkin );
                shared_ptr<Mesh> kept = Mesh::create( MeshCPUAccess::Keep );
                kept->setVertices( std::move( listKeptVertex ) );
                if ( kept->setSkin( std::move( listKeptSkin ), mesh->getSkinBinding() ) == false )
                {
                    // 스킨 없는 몸은 자를 수 없다(setSkin 이 까닭을 남겼다). 자르지 않은 것으로 돌려준다.
                    outPieces = SeverPieces{};
                    return mesh;
                }
                // 낮은 단계도 같이 자른다(스킨을 먼저 둔 뒤 — `setSkin` 은 LOD 를 뗀다). 받지 못하면 setLODs 가 오류를 남기고 LOD 0 만 남는다.
                if ( mesh->getLODs().empty() == false )
                    (void)kept->setLODs( severLODLevels( *mesh, skeleton, regionTable, regionIndex ) );
                return kept;
            }

            /**
             * @brief 조각 정점을 현재 포즈로 스키닝해 월드로 옮기고, 무게중심 기준 좌표로 바꿉니다. 무게중심을 돌려줍니다.
             * @details 볼록 껍질 점은 고르게 솎아 `kMaxHullPoint` 개 안팎으로 @p outHull 에 담는다.
             */
            static float3 poseAndCenterPiece( vector<MeshVertex>& inoutListPieceVertex, const vector<MeshSkinVertex>& listPieceSkin, const vector<float4x4>& listPalette,
                                              const float4x4& unitWorld, PhysicsShapeDesc3D& outHull )
            {
                float3 center{};
                for ( size_t vertexIndex = 0; vertexIndex < inoutListPieceVertex.size(); ++vertexIndex )
                {
                    MeshSkinBinding::skinVertex( listPalette, listPieceSkin[vertexIndex], inoutListPieceVertex[vertexIndex] );
                    MeshVertex&  vertex    = inoutListPieceVertex[vertexIndex];
                    const float3 world     = float3::transform( float3{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] }, unitWorld );
                    const float3 normal    = float3::transformVector( float3{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] }, unitWorld ).normalize();
                    vertex._arrPosition[0] = world._x;
                    vertex._arrPosition[1] = world._y;
                    vertex._arrPosition[2] = world._z;
                    vertex._arrNormal[0]   = normal._x;
                    vertex._arrNormal[1]   = normal._y;
                    vertex._arrNormal[2]   = normal._z;
                    center += world;
                }
                center *= 1.0f / static_cast<float32>( MathUtil::max<size_t>( inoutListPieceVertex.size(), 1 ) );
                outHull._type       = PhysicsShapeType3D::ConvexHull;
                const size_t stride = MathUtil::max<size_t>( 1, inoutListPieceVertex.size() / kMaxHullPoint );
                for ( size_t vertexIndex = 0; vertexIndex < inoutListPieceVertex.size(); ++vertexIndex )
                {
                    MeshVertex& vertex = inoutListPieceVertex[vertexIndex];
                    vertex._arrPosition[0] -= center._x;
                    vertex._arrPosition[1] -= center._y;
                    vertex._arrPosition[2] -= center._z;
                    if ( vertexIndex % stride == 0 )
                        outHull._listPoint.push_back( float3{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] } );
                }
                return center;
            }

            /** @brief 되돌린 조각 가운데 @p region 의 것이 아직 메시가 없으면 @p inoutPieces(그 영역을 자른 정점)를 자른 순간의 포즈로 옮겨 겁니다. 셰이프는 상태가 든 것이다. */
            static void attachRestoredPieceMesh( const GameObjectManager* pManager, const vector<SkeletalDismembermentComponent::SeveredPiece>& listPiece, const hashed_string& region,
                                                 SeverPieces& inoutPieces )
            {
                if ( pManager == nullptr || inoutPieces._listVertex.empty() )
                    return;
                for ( const SkeletalDismembermentComponent::SeveredPiece& piece : listPiece )
                {
                    const GameObject* const pPiece = piece._region == region ? pManager->resolveGameObject( piece._object ) : nullptr;
                    MeshComponent* const    pDraw  = pPiece != nullptr ? pPiece->getComponent<MeshComponent>() : nullptr;
                    if ( pDraw == nullptr || pDraw->getMesh() != nullptr )
                        continue;
                    PhysicsShapeDesc3D unusedHull;
                    (void)poseAndCenterPiece( inoutPieces._listVertex, inoutPieces._listSkin, piece._listPalette, piece._unitWorld, unusedHull );
                    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                    mesh->setVertices( std::move( inoutPieces._listVertex ) );
                    pDraw->setMesh( std::move( mesh ) );
                    return;
                }
            }
        };

        /** @brief 떨어뜨린 조각을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        const StatefulComponentRegistrar<SkeletalDismembermentComponent> s_skeletalDismembermentComponentStateRegistration{ "SkeletalDismembermentComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    SkeletalDismembermentComponent::SkeletalDismembermentComponent()
        : _pRegionTable{}
        , _listPiece{}
        , _meshSubscription{}
        , _pIntactMesh{}
        , _pSeveredMesh{}
        , _bTableLoaded{ SW_FALSE }
        , _bRestorePending{ SW_FALSE }
    {
        setCanEverTick( false );
    }

    void SkeletalDismembermentComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadRegionTable();
        _bRestorePending = _listSeveredRegion.empty() == false;
        setCanEverTick( _bRestorePending ); // 되돌린 영역이 있을 때만 — 몸 메시(외형이 합친 것)와 래그돌 바디는 시작 뒤에 선다
    }

    void SkeletalDismembermentComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        GameObject* const            pOwner = getOwner();
        const SkeletalMeshComponent* pUnit  = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        if ( _bRestorePending == false )
        {
            setCanEverTick( false );
            return;
        }
        // 몸 메시와 래그돌 바디가 모두 선 뒤에 자른다 — 바디가 서기 전에 떼면 뒤에 선 바디가 다시 켜진 채로 남는다.
        const RagdollComponent* pRagdoll   = pOwner != nullptr ? pOwner->getComponent<RagdollComponent>() : nullptr;
        const bool              bMeshReady = _bTableLoaded && pUnit != nullptr && pUnit->getMesh() != nullptr && pUnit->getMesh()->hasSkin();
        const bool              bBodyReady = pRagdoll == nullptr || pRagdoll->getPhysicsAsset() == nullptr || pRagdoll->getRagdoll()._listBody.empty() == false;
        if ( bMeshReady && bBodyReady )
        {
            context.deferPostTickOnComponent( *this, []( SkeletalDismembermentComponent& severing )
            { severing.restoreSeveredRegions(); } );
        }
    }

    void SkeletalDismembermentComponent::restoreSeveredRegions()
    {
        GameObject* const      pOwner = getOwner();
        SkeletalMeshComponent* pUnit  = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        if ( pUnit == nullptr || pUnit->getMesh() == nullptr )
            return;
        _bRestorePending = false;
        severCurrentMesh( *pUnit ); // 표보다 먼저 선 메시는 사건 때 자르지 못했다
        for ( size_t index = 0; index < _listSeveredRegion.size(); )
        {
            const optional<uint32> regionIndex = findRegionIndex( _listSeveredRegion[index] );
            if ( regionIndex.has_value() )
            {
                applySeveredRegion( *regionIndex );
                ++index;
                continue;
            }
            SW_LOG_WARNING_ID( "SkeletalDismemberment.RestoreSkipped", "'%#': the saved severed region '%#' is not in '%#' - it stays whole", pOwner->getName().c_str(), _listSeveredRegion[index].c_str(),
                               _regionTablePath.c_str() );
            _listSeveredRegion.erase( _listSeveredRegion.begin() + static_cast<ptrdiff_t>( index ) );
        }
    }

    void SkeletalDismembermentComponent::onEndPlay()
    {
        destroyPieces();
        Component::onEndPlay();
    }

    void SkeletalDismembermentComponent::destroyPieces()
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        for ( const SeveredPiece& piece : _listPiece )
        {
            if ( pManager != nullptr )
                pManager->destroyGameObject( piece._object );
        }
        _listPiece.clear();
    }

    void SkeletalDismembermentComponent::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        // 읽기는 지역 목록에 받아 끝까지 맞을 때만 조각을 다시 세운다. 반쯤 읽은 목록으로 바디를 세우지 않는다.
        vector<SeveredPiece>  listRead;
        vector<SeveredPiece>& listPiece   = io.isWriting() ? _listPiece : listRead;
        constexpr uint32      kPieceBytes = sizeof( uint32 ) + sizeof( float3 ) + sizeof( uint32 ) * 2 + sizeof( float4x4 );
        io.list( listPiece, kPieceBytes, [&io]( SeveredPiece& piece )
        {
            io.value( piece._region );
            io.value( piece._center );
            io.list( piece._listHullPoint );
            io.list( piece._listPalette );
            io.value( piece._unitWorld );
        } );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 자른 차례로 지금 세운다. 리플레이 키의 물리 상태는 다음 물리 프레임에 이 바디를 (주인, 차례)로 짝짓는다(`spawnPiece` 가 적는다).
        destroyPieces();
        for ( size_t pieceIndex = 0; pieceIndex < listRead.size(); ++pieceIndex )
        {
            spawnPiece( listRead[pieceIndex], DerivedKey::make( 0, static_cast<uint32>( pieceIndex ) ), nullptr, float3{} );
        }
        _listPiece = std::move( listRead );
    }

    void SkeletalDismembermentComponent::spawnPiece( SeveredPiece& inoutPiece, DerivedKey key, shared_ptr<Mesh> mesh, const float3& impulse )
    {
        GameObject* const                  pOwner   = getOwner();
        GameObjectManager* const           pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        const SkeletalMeshComponent* const pUnit    = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        if ( pManager == nullptr )
            return;
        StringBuilder<constant::buffer::kMax256> pieceName;
        pieceName.appendFormat( "%#_%#", pOwner->getName().c_str(), inoutPiece._region.c_str() );
        GameObject*         pPiece = pManager->createGameObject( hashed_string( pieceName.view() ) );
        RigidBodyComponent* pBody  = pPiece != nullptr ? pPiece->addComponent<RigidBodyComponent>() : nullptr;
        MeshComponent*      pDraw  = pPiece != nullptr ? pPiece->addComponent<MeshComponent>() : nullptr;
        // 자른 순간의 포즈로 만든 파생이다(그 메시는 파일이 아니다). 상태에는 셰이프 · 포즈가 실리고 복원이 다시 세워 (이 컴포넌트, 조각 칸 번호)로 짝짓는다.
        if ( pPiece != nullptr )
            recordDerived( *pPiece, key );
        if ( pBody == nullptr || pDraw == nullptr )
            return;
        PhysicsShapeDesc3D hull;
        hull._type      = PhysicsShapeType3D::ConvexHull;
        hull._listPoint = inoutPiece._listHullPoint;
        pBody->setShape( hull );
        pBody->setLayer( _pieceLayer );
        pBody->setMaterial( _pieceMaterial );
        pBody->setMass( _pieceMass );
        pBody->setBodyType( PhysicsBodyType::Dynamic );
        pBody->setWorldPosition( inoutPiece._center );
        if ( impulse.getLengthSquared() > 0.0f )
            pBody->addImpulse( impulse );
        if ( mesh != nullptr )
            pDraw->setMesh( std::move( mesh ) );
        if ( pUnit != nullptr && pUnit->getMaterialPath().empty() == false )
            pDraw->setMaterialPath( pUnit->getMaterialPath().view() );
        else if ( pUnit != nullptr )
            pDraw->setMaterial( pUnit->getMaterial() );
        inoutPiece._object = pPiece->getHandle();
    }

    SpawnStateReset SkeletalDismembermentComponent::resetToSpawnState()
    {
        destroyPieces();
        GameObject*            pOwner = getOwner();
        SkeletalMeshComponent* pUnit  = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        shared_ptr<Mesh>       intact = std::move( _pIntactMesh );
        // 목록을 먼저 비운다. 온전한 메시를 걸면 메시 사건(`handleSkinnedMeshResolved`)이 남은 영역으로 그 자리에서 다시 자른다.
        _pIntactMesh.reset();
        _pSeveredMesh.reset();
        _listSeveredRegion.clear();
        _bRestorePending = false;
        if ( intact != nullptr && pUnit != nullptr )
            pUnit->setMesh( std::move( intact ) );
        return SpawnStateReset::Reset;
    }

    void SkeletalDismembermentComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        static const hashed_string s_pathName( "_regionTablePath" );
        if ( propertyName == s_pathName )
            loadRegionTable();
    }

    void SkeletalDismembermentComponent::setRegionTablePath( string_view path )
    {
        _regionTablePath = path;
        loadRegionTable();
    }

    void SkeletalDismembermentComponent::loadRegionTable()
    {
        _bTableLoaded = false;
        _pRegionTable.reset();
        if ( _regionTablePath.empty() )
            return;
        // 영역 표는 외형과 같은 공유 캐시의 한 벌이다(엔진 기본 연산으로 읽는다 — `FitSolver` 의 것과 같다).
        _pRegionTable = SharedAssetCache<FitTables>::acquire( _regionTablePath.path() );
        if ( _pRegionTable == nullptr )
        {
            SW_LOG_ERROR_ID( "SkeletalDismemberment.RegionTableCouldNot", "'%#': region table '%#' could not be loaded", getOwner() != nullptr ? getOwner()->getName().c_str() : "(no owner)", _regionTablePath.c_str() );
            return;
        }
        for ( const hashed_string& region : _listSeverableRegion )
        {
            if ( findRegionIndex( region ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "SkeletalDismemberment.SeverableRegionNot", "'%#': severable region '%#' is not in '%#'", getOwner() != nullptr ? getOwner()->getName().c_str() : "(no owner)", region.c_str(),
                                 _regionTablePath.c_str() );
            }
        }
        _bTableLoaded = true;
    }

    const CharacterSurfaceState* SkeletalDismembermentComponent::findSurfaceState() const
    {
        const GameObject*                   pOwner      = getOwner();
        const CharacterAppearanceComponent* pAppearance = pOwner != nullptr ? pOwner->getComponent<CharacterAppearanceComponent>() : nullptr;
        return pAppearance != nullptr && pAppearance->hasSurfaceState() ? &pAppearance->getSurfaceState() : nullptr;
    }

    uint32 SkeletalDismembermentComponent::getBodyMeshLODCount() const
    {
        const GameObject*            pOwner = getOwner();
        const SkeletalMeshComponent* pUnit  = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        return pUnit != nullptr && pUnit->getMesh() != nullptr ? pUnit->getMesh()->getLODCount() : 0u;
    }

    const vector<BodyRegionDef>& SkeletalDismembermentComponent::getRegions() const
    {
        static const vector<BodyRegionDef> s_noRegion{}; // 표를 받기 전 · 못 받았을 때는 영역 없음이다(자를 곳이 없다)
        return _pRegionTable != nullptr ? _pRegionTable->getRegions() : s_noRegion;
    }

    optional<uint32> SkeletalDismembermentComponent::findRegionIndex( const hashed_string& region ) const
    {
        if ( _pRegionTable == nullptr )
            return nullopt; // 표를 받기 전 · 못 받았을 때는 영역이 없다(`getRegions` 와 같다)
        return _pRegionTable->findRegionIndex( region );
    }

    optional<float32> SkeletalDismembermentComponent::findRegionSurfaceValue( const hashed_string& region ) const
    {
        const optional<uint32>             regionIndex = findRegionIndex( region );
        const CharacterSurfaceState* const pSurface    = findSurfaceState();
        if ( regionIndex.has_value() == false || pSurface == nullptr )
            return nullopt;
        return pSurface->getRegionValue( *regionIndex, _severedSurfaceChannel );
    }

    hashed_string SkeletalDismembermentComponent::findRegionOfBone( const hashed_string& bone ) const
    {
        for ( const BodyRegionDef& region : getRegions() )
        {
            for ( const hashed_string& regionBone : region._listBone )
            {
                if ( regionBone == bone )
                    return region._name;
            }
        }
        return hashed_string{};
    }

    void SkeletalDismembermentComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _fatalHitSubscription = GameObjectEvents::listen<&SkeletalDismembermentComponent::handleFatalHit>( *this, &GameObjectEvents::_fatalHitReceived );
        _meshSubscription     = GameObjectEvents::listen<&SkeletalDismembermentComponent::handleSkinnedMeshResolved>( *this, &GameObjectEvents::_skinnedMeshResolved );
    }

    void SkeletalDismembermentComponent::handleSkinnedMeshResolved( const SkeletalMeshComponent& unit )
    {
        SkeletalMeshComponent* pUnit = getOwner() != nullptr ? getOwner()->getComponent<SkeletalMeshComponent>() : nullptr;
        if ( pUnit == &unit )
            severCurrentMesh( *pUnit );
    }

    void SkeletalDismembermentComponent::severCurrentMesh( SkeletalMeshComponent& unit )
    {
        using Internal             = SkeletalDismembermentComponentInternal;
        const bool bHasRegions     = _listSeveredRegion.empty() == false && _pRegionTable != nullptr;
        const bool bNewSkinnedMesh = bHasRegions && unit.getMesh() != nullptr && unit.getMesh() != _pSeveredMesh && unit.getMesh()->hasSkin();
        if ( bNewSkinnedMesh == false )
            return;
        _pIntactMesh             = unit.getMesh();
        shared_ptr<Mesh> current = _pIntactMesh;
        for ( const hashed_string& region : _listSeveredRegion )
        {
            const optional<uint32> regionIndex = findRegionIndex( region );
            Internal::SeverPieces  pieces;
            if ( regionIndex.has_value() )
                current = Internal::severMesh( current, unit.getSkeleton(), *_pRegionTable, *regionIndex, pieces ); // 새 메시에 그 영역이 없으면 그대로다
            Internal::attachRestoredPieceMesh( getOwner()->getManager(), _listPiece, region, pieces );
        }
        _pSeveredMesh = current;
        unit.setMesh( std::move( current ) );
    }

    void SkeletalDismembermentComponent::handleFatalHit( const HitInfo& hit )
    {
        if ( _bTableLoaded == false )
            return;
        // 맞은 래그돌 바디 → 그 뼈 → 영역.
        const GameObject*       pOwner    = getOwner();
        const RagdollComponent* pRagdoll  = pOwner != nullptr ? pOwner->getComponent<RagdollComponent>() : nullptr;
        const PhysicsAsset*     pAsset    = pRagdoll != nullptr ? pRagdoll->getPhysicsAsset() : nullptr;
        const optional<uint32>  bodyIndex = pRagdoll != nullptr ? pRagdoll->findHitBodyIndex( hit ) : optional<uint32>{};
        // 래그돌 바디가 아닌 곳(다른 충돌체)에 맞은 치명타는 자를 영역이 없다 — 묻는 자리라 없음이 답이다.
        const bool bInvalidBodyRegion = pAsset == nullptr || bodyIndex.has_value() == false || *bodyIndex >= pAsset->_listBody.size();
        if ( bInvalidBodyRegion )
            return;
        const hashed_string region = findRegionOfBone( pAsset->_listBody[*bodyIndex]._bone );
        if ( region.empty() || VectorUtil::contains( _listSeverableRegion, region ) == false )
            return;
        (void)severRegion( region, hit._direction * hit._impulse );
    }

    bool SkeletalDismembermentComponent::severRegion( const hashed_string& region, const float3& impulse )
    {
        using Internal                     = SkeletalDismembermentComponentInternal;
        GameObject*            pOwner      = getOwner();
        GameObjectManager*     pManager    = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        SkeletalMeshComponent* pUnit       = pOwner != nullptr ? pOwner->getComponent<SkeletalMeshComponent>() : nullptr;
        const optional<uint32> foundRegion = findRegionIndex( region );
        if ( foundRegion.has_value() == false )
        {
            SW_LOG_ERROR_ID( "SkeletalDismemberment.SeverUnknownRegion", "'%#': cannot sever region '%#' - it is not in '%#'", pOwner != nullptr ? pOwner->getName().c_str() : "(no owner)", region.c_str(),
                             _regionTablePath.c_str() );
            return false;
        }
        const bool bCannotSever = pManager == nullptr || pUnit == nullptr || pUnit->getMesh() == nullptr || pUnit->getMesh()->hasSkin() == false;
        if ( bCannotSever )
            return false;
        if ( VectorUtil::contains( _listSeveredRegion, region ) )
            return false;

        // 1 · 2) 몸 메시에서 영역을 빼고 남은 몸으로 바꾼다.
        const shared_ptr<Mesh> mesh = pUnit->getMesh();
        Internal::SeverPieces  pieces;
        shared_ptr<Mesh>       kept = Internal::severMesh( mesh, pUnit->getSkeleton(), *_pRegionTable, *foundRegion, pieces );
        if ( kept == mesh )
            return false;
        if ( _pIntactMesh == nullptr )
            _pIntactMesh = mesh; // 처음 자를 때만 — 다음 영역은 이미 자른 몸에서 자른다
        _pSeveredMesh                           = kept;
        vector<MeshVertex>&     listPieceVertex = pieces._listVertex;
        vector<MeshSkinVertex>& listPieceSkin   = pieces._listSkin;
        pUnit->setMesh( std::move( kept ) );

        // 3) 떨어진 조각: 현재 포즈로 스키닝해 정적 메시로 만들고, 그 정점의 볼록 껍질로 강체를 만든다. 포즈는 되돌린 뒤 메시를 다시 만들려고 함께 둔다.
        SeveredPiece piece;
        piece._region      = region;
        piece._listPalette = pUnit->getSkinPalette();
        piece._unitWorld   = pUnit->getWorldMatrix();
        PhysicsShapeDesc3D hull;
        piece._center              = Internal::poseAndCenterPiece( listPieceVertex, listPieceSkin, piece._listPalette, piece._unitWorld, hull );
        piece._listHullPoint       = std::move( hull._listPoint );
        shared_ptr<Mesh> pieceMesh = Mesh::create( MeshCPUAccess::Keep );
        pieceMesh->setVertices( std::move( listPieceVertex ) );
        spawnPiece( piece, DerivedKey::make( 0, static_cast<uint32>( _listPiece.size() ) ), std::move( pieceMesh ), impulse ); // 조각 목록은 뒤에 붙고 통째로만 비워, 칸 번호가 안정 정체다
        _listPiece.push_back( std::move( piece ) );

        applySeveredRegion( *foundRegion );
        _listSeveredRegion.push_back( region );
        return true;
    }

    void SkeletalDismembermentComponent::applySeveredRegion( uint32 regionIndex )
    {
        GameObject* const    pOwner = getOwner();
        const hashed_string& region = getRegions()[regionIndex]._name;
        // 4) 그 영역 뼈의 래그돌 바디를 끈다. 보이지 않는 바디가 남아 부딪히지 않게 하려는 것이다.
        RagdollComponent* pRagdoll = pOwner->getComponent<RagdollComponent>();
        if ( pRagdoll != nullptr )
            pRagdoll->detachBoneBodies( getRegions()[regionIndex]._listBone );

        // 5) 표면 상태: 잘린 영역에 피를 올린다 — 외형의 한 벌에(그래야 머티리얼로 올라간다). 외형 영역은 몸 피팅 표 순서라 절단 표와 같은 표여야 한다.
        CharacterAppearanceComponent* pAppearance = pOwner->getComponent<CharacterAppearanceComponent>();
        CharacterSurfaceState*        pSurface    = pAppearance != nullptr && pAppearance->hasSurfaceState() ? &pAppearance->getSurfaceState() : nullptr;
        if ( pSurface == nullptr || pSurface->getRegionCount() != static_cast<uint32>( getRegions().size() ) )
        {
            SW_LOG_ERROR_ID( "SkeletalDismemberment.AppearanceSurfaceMissing",
                             "'%#': no appearance surface state with the %# regions of '%#' - give the appearance _surfaceChannelsPath and the body the same fitTables (the blood of '%#' is not shown)",
                             pOwner->getName().c_str(), static_cast<uint32>( getRegions().size() ), _regionTablePath.c_str(), region.c_str() );
        }
        else
        {
            (void)pSurface->setRegionValue( regionIndex, _severedSurfaceChannel, 1.0f );
        }
    }
} // namespace sw
