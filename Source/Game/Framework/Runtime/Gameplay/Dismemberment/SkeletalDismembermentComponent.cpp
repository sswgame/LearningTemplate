#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/CharacterMeshUtil.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/DismemberResult.h"

namespace sw
{
    namespace
    {
        struct SkeletalDismembermentComponentInternal
        {
            static constexpr uint32 kMaxHullPoint = 256; ///< 볼록 껍질 점 상한(넘으면 고르게 솎는다)

            /** @brief 형상(인덱스)을 인덱스 없는 정점 목록으로 펼쳐 덧붙입니다(캡). 색은 흰색입니다. */
            static void appendUnindexed( const AppearanceGeometry& geometry, vector<MeshVertex>& inoutListVertex, vector<MeshSkinVertex>* pInOutListSkin )
            {
                for ( const uint32 index : geometry._listIndex )
                {
                    inoutListVertex.push_back( MeshVertex::make( geometry._listPosition[index], geometry._listNormal[index], geometry._listUV[index] ) );
                    if ( pInOutListSkin != nullptr )
                        pInOutListSkin->push_back( geometry.isSkinned() ? geometry._listSkin[index] : MeshSkinVertex{} );
                }
            }

            /**
             * @brief 1 단계입니다. 위치로 이은 형상(`CharacterMeshUtil::makeWeldedGeometry` — 위상: 경계 고리, 캡)과 정점마다의 영역입니다. 자를 영역과 무관해 영역마다 다시 쓴다.
             * @details 영역 매기기는 스켈레톤의 레퍼런스 포즈로 한다.
             */
            struct WeldedBody
            {
                AppearanceGeometry _geometry{};
                vector<uint16>     _listVertexRegion{};

                static WeldedBody make( const Mesh& mesh, const Skeleton& skeleton, const FitTables& regionTable )
                {
                    WeldedBody body;
                    CharacterMeshUtil::makeWeldedGeometry( mesh, body._geometry );
                    CharacterBoneArray bones;
                    CharacterPoseUtil::makeBindBones( skeleton, bones );
                    regionTable.assignRegions( body._geometry, bones, body._listVertexRegion );
                    return body;
                }

                /**
                 * @brief 영역 @p regionIndex 를 잘라 삼각형마다 잘렸는지와 두 캡만 남깁니다(잘린 삼각형이 없으면 빈 결과). 삼각형 i 는 메시의 삼각형 i 이고, 나눈 메시는 원래 정점을 쓴다.
                 */
                DismemberResult cutRegion( uint32 regionIndex ) const
                {
                    DismemberResult result;
                    const uint16    severedRegion = static_cast<uint16>( regionIndex );
                    const bool      bSevered      = DismemberResult::severRegions( _geometry, vector_reference<const uint16>{ _listVertexRegion.data(), _listVertexRegion.size() },
                                                                                   vector_reference<const uint16>{ &severedRegion, 1 }, result );
                    if ( bSevered == false )
                        return DismemberResult{};
                    result._remaining = AppearanceGeometry{};
                    result._severed   = AppearanceGeometry{};
                    return result;
                }
            };

            /** @brief 원래 정점(이음매 그대로) 가운데 떨어진 쪽(@p bSevered) 또는 남은 쪽의 삼각형을 삼각형 목록으로 풀고, 그쪽 캡을 스킨 정점으로 붙입니다. */
            static void appendSide( const Mesh& mesh, const DismemberResult& cut, bool bSevered, vector<MeshVertex>& outListVertex, vector<MeshSkinVertex>& outListSkin )
            {
                const vector<MeshVertex>&     listVertex    = mesh.getCPUView().getVertices();
                const vector<uint32>&         listIndex     = mesh.getIndices();
                const vector<MeshSkinVertex>& listSkin      = mesh.getSkinVertices();
                const uint32                  triangleCount = mesh.getIndexCount() / 3;
                for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
                {
                    if ( ( cut._listTriangleSevered[triangle] == SW_TRUE ) != bSevered )
                        continue;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 vertexIndex = listIndex[triangle * 3 + corner];
                        outListVertex.push_back( listVertex[vertexIndex] );
                        outListSkin.push_back( listSkin[vertexIndex] );
                    }
                }
                appendUnindexed( bSevered ? cut._severedCap : cut._remainingCap, outListVertex, &outListSkin );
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
                if ( level->setSkin( std::move( listLevelSkin ), mesh.getSkinBinding() ) == false )
                    level = nullptr;
                return level;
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
                    if ( source == nullptr )
                        break;
                    const DismemberResult cut = WeldedBody::make( *source, skeleton, regionTable ).cutRegion( regionIndex );
                    if ( cut._listTriangleSevered.empty() )
                        break;
                    vector<MeshVertex>     listKeptVertex;
                    vector<MeshSkinVertex> listKeptSkin;
                    appendSide( *source, cut, false, listKeptVertex, listKeptSkin );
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

            /** @brief @p mesh 를 @p cut 대로 자르고 남은 몸 메시입니다(캡 · 낮은 상세 단계 포함). 스킨을 받지 못하면 nullptr 입니다(`setSkin` 이 까닭을 남겼다). */
            static shared_ptr<Mesh> makeKeptMesh( const Mesh& mesh, const Skeleton& skeleton, const FitTables& regionTable, uint32 regionIndex, const DismemberResult& cut )
            {
                vector<MeshVertex>     listKeptVertex;
                vector<MeshSkinVertex> listKeptSkin;
                appendSide( mesh, cut, false, listKeptVertex, listKeptSkin );
                shared_ptr<Mesh> kept = Mesh::create( MeshCPUAccess::Keep );
                kept->setVertices( std::move( listKeptVertex ) );
                if ( kept->setSkin( std::move( listKeptSkin ), mesh.getSkinBinding() ) == false )
                    return nullptr;
                // 낮은 단계도 같이 자른다(스킨을 먼저 둔 뒤 — `setSkin` 은 LOD 를 뗀다). 받지 못하면 setLODs 가 오류를 남기고 LOD 0 만 남는다.
                if ( mesh.getLODs().empty() == false )
                    (void)kept->setLODs( severLODLevels( mesh, skeleton, regionTable, regionIndex ) );
                return kept;
            }

            /**
             * @brief 조각 정점을 현재 포즈로 스키닝해 월드로 옮기고, 무게중심 기준 좌표로 바꿉니다. 무게중심을 돌려줍니다.
             * @details 볼록 껍질 점은 고르게 솎아 `kMaxHullPoint` 개 안팎으로 @p outHull 에 담는다. 정점끼리 독립인 스키닝만 나눠 돌리고 합은 정점 순서로 더해, 나눈 수가 달라도 결과가 같다. @p pTasks 가 nullptr 이면 부른 스레드가 다 돈다.
             */
            static float3 poseAndCenterPiece( TaskSubsystem* pTasks, vector<MeshVertex>& inoutListPieceVertex, const vector<MeshSkinVertex>& listPieceSkin,
                                              const vector<float4x4>& listPalette, const float4x4& unitWorld, PhysicsShapeDesc3D& outHull )
            {
                // 본문은 스킨 · 팔레트를 읽기만 하고 제 구간의 정점에만 쓴다.
                TaskSubsystem::parallelFor(
                    pTasks, static_cast<uint32>( inoutListPieceVertex.size() ), ParallelSchedule::byCost(),
                    [&listPieceSkin, &listPalette, &unitWorld]( uint32 start, uint32 end, span<MeshVertex> outListVertex )
                {
                    for ( uint32 vertexIndex = start; vertexIndex < end; ++vertexIndex )
                    {
                        MeshVertex& vertex = outListVertex[vertexIndex - start];
                        MeshSkinBinding::skinVertex( listPalette, listPieceSkin[vertexIndex], vertex );
                        vertex.setPosition( float3::transform( vertex.getPosition(), unitWorld ) );
                        vertex.setNormal( float3::transformVector( vertex.getNormal(), unitWorld ).normalized() );
                    }
                },
                    span<MeshVertex>( inoutListPieceVertex ) );
                float3 center{};
                for ( const MeshVertex& vertex : inoutListPieceVertex )
                {
                    center += vertex.getPosition();
                }
                center *= 1.0f / static_cast<float32>( MathUtil::max<size_t>( inoutListPieceVertex.size(), 1 ) );
                outHull._type       = PhysicsShapeType3D::ConvexHull;
                const size_t stride = MathUtil::max<size_t>( 1, inoutListPieceVertex.size() / kMaxHullPoint );
                for ( size_t vertexIndex = 0; vertexIndex < inoutListPieceVertex.size(); ++vertexIndex )
                {
                    MeshVertex& vertex = inoutListPieceVertex[vertexIndex];
                    vertex.setPosition( vertex.getPosition() - center );
                    if ( vertexIndex % stride == 0 )
                        outHull._listPoint.push_back( vertex.getPosition() );
                }
                return center;
            }

            /** @brief 조각 @p piece 가 아직 메시를 받지 못해 숨어 있으면(`spawnPiece`) 그 메시 컴포넌트입니다. 이미 보이거나 지워졌으면 nullptr 입니다. */
            static MeshComponent* findHiddenPieceDraw( const GameObjectManager* pManager, const GameObjectHandle& piece )
            {
                const GameObject* const pPiece = pManager != nullptr ? pManager->resolveGameObject( piece ) : nullptr;
                MeshComponent* const    pDraw  = pPiece != nullptr ? pPiece->getComponent<MeshComponent>() : nullptr;
                return pDraw != nullptr && pDraw->isVisible() == false ? pDraw : nullptr;
            }
        };

        /** @brief 떨어뜨린 조각을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        SW_COMPONENT_STATE_CODEC( SkeletalDismembermentComponent )
    } // namespace

    /**
     * @struct SkeletalDismembermentCutPlan
     * @brief 몸 메시 하나를 영역마다 어떻게 자를지(삼각형 마스크 · 캡) 맞기 전에 워커에서 구해 둔 것입니다. 용접과 영역 매기기가 비싸 자르는 프레임에서 뺀다(언리얼 Mutable · 지오메트리 컬렉션이 자를 자리를 미리 굽는 자리).
     * @details 워커는 쥔 참조만 읽는다. 입력이 같으면 그 자리에서 구한 것과 같은 값이라, 준비되지 않았을 때 그 자리에서 구해도 결과가 갈리지 않는다.
     */
    struct SkeletalDismembermentCutPlan
    {
        shared_ptr<Mesh>            _mesh{};
        IdentityToken               _meshContent{}; ///< 계획을 세운 내용 — 메시가 다시 읽히면 맞지 않는다
        shared_ptr<const Skeleton>  _skeleton{};
        shared_ptr<const FitTables> _regionTable{};
        vector<DismemberResult>     _listCut{}; ///< 표의 영역 순서. 잘린 삼각형이 없는 영역은 빈 결과다
        atomic<bool>                _bDone{ false };

        /** @brief 유닛이 지금 그리는 몸과 영역 표로 세운 계획이면 true 입니다. */
        bool matches( const SkeletalMeshComponent& unit, const FitTables* pRegionTable ) const
        {
            const bool bSameMesh = unit.findSkinSourceMesh() == _mesh && _mesh->getContentID() == _meshContent;
            return bSameMesh && &unit.getSkeleton() == _skeleton.get() && pRegionTable == _regionTable.get();
        }

        void run()
        {
            SW_PROFILE_SCOPE( "Dismemberment.CutPlan" );
            const SkeletalDismembermentComponentInternal::WeldedBody body = SkeletalDismembermentComponentInternal::WeldedBody::make( *_mesh, *_skeleton, *_regionTable );
            for ( uint32 regionIndex = 0; regionIndex < static_cast<uint32>( _regionTable->getRegions().size() ); ++regionIndex )
            {
                _listCut.push_back( body.cutRegion( regionIndex ) );
            }
            _bDone.store( true, std::memory_order_release );
        }
    };

    /**
     * @struct SkeletalDismembermentCutPlanTable
     * @brief 살아 있는 자르기 계획들입니다. 같은 몸 메시를 나누는 적들이 계획도 나눈다. 약한 참조라 쓰는 몸이 없으면 사라진다. 게임 스레드에서만 쓴다(`CharacterAppearanceInFlightTable` 과 같은 자리).
     */
    struct SkeletalDismembermentCutPlanTable
    {
        static constexpr const utf8* kModuleProviderName = "SkeletalDismembermentCutPlanTable";

        vector<weak_ptr<SkeletalDismembermentCutPlan>> _listPlan;
    };

    SW_MODULE_PROVIDER( Engine, SkeletalDismembermentCutPlanTable, SkeletalDismembermentCutPlanTable );

    /**
     * @struct SkeletalDismembermentSeverBuild
     * @brief 몸 메시 하나에서 영역들을 차례로 잘라 남은 몸(탄젠트 · 낮은 상세 단계 자르기)과 조각의 메시를 짓는 일입니다. 새 절단은 영역 하나, 이미 잘린 몸이 새 메시를 받았으면 잘린 영역 모두다.
     * @details 게임 스레드가 입력을 채워 내고 끝나면 건다(`finishSeverBuilds`). 입력은 넘긴 뒤 바뀌지 않는다. 버려도 태스크가 자기 참조를 쥐어 끝까지 돌고 결과는 버려진다.
     */
    struct SkeletalDismembermentSeverBuild
    {
        /** @brief 자를 영역 하나와 그 조각입니다. */
        struct Region
        {
            uint32             _regionIndex{ 0 };  ///< 표의 순서
            DismemberResult    _cut{};             ///< 이미 구한 자르기. 비면 짓는 쪽이 구한다
            GameObjectHandle   _piece{};           ///< 메시를 받을 조각. 없으면 무효
            vector<MeshVertex> _listPieceVertex{}; ///< 자른 순간의 포즈를 먹인 조각 정점. 비고 팔레트가 있으면 짓는 쪽이 만든다
            vector<float4x4>   _listPalette{};     ///< 되돌린 조각을 자른 순간의 스킨 팔레트
            float4x4           _unitWorld{};       ///< 되돌린 조각을 자른 순간의 유닛 월드 행렬
        };
        struct Input
        {
            shared_ptr<Mesh>            _mesh{}; ///< 자르기 전에 유닛이 그리던 몸
            shared_ptr<const Skeleton>  _skeleton{};
            shared_ptr<const FitTables> _regionTable{};
            vector<Region>              _listRegion{};
            bool                        _bHidesBody{ false }; ///< 걸 때까지 몸을 숨긴다(새 메시에는 잘린 팔이 다시 붙어 있다)
        };
        struct Output
        {
            shared_ptr<Mesh>         _keptMesh{};      ///< 남은 몸. 자른 것이 없거나 스킨을 받지 못했으면 nullptr
            vector<shared_ptr<Mesh>> _listPieceMesh{}; ///< 떨어진 조각(`_listRegion` 과 같은 자리). 없으면 nullptr
        };

        Input        _input{};
        Output       _output{};
        atomic<bool> _bDone{ false };

        static Output build( const Input& input )
        {
            using Internal = SkeletalDismembermentComponentInternal;
            SW_PROFILE_SCOPE( "Dismemberment.SeverBuild" );
            Output           output;
            shared_ptr<Mesh> current = input._mesh;
            for ( const Region& region : input._listRegion )
            {
                DismemberResult found;
                if ( region._cut._listTriangleSevered.empty() )
                    found = Internal::WeldedBody::make( *current, *input._skeleton, *input._regionTable ).cutRegion( region._regionIndex );
                const DismemberResult& cut             = region._cut._listTriangleSevered.empty() ? found : region._cut;
                const bool             bCuts           = cut._listTriangleSevered.empty() == false; // 새 메시에 그 영역이 없으면 그대로다
                vector<MeshVertex>     listPieceVertex = region._listPieceVertex;
                if ( bCuts && region._listPalette.empty() == false )
                {
                    Internal::SeverPieces pieces;
                    Internal::appendSide( *current, cut, true, pieces._listVertex, pieces._listSkin );
                    PhysicsShapeDesc3D unusedHull; // 셰이프는 상태가 든 것이다
                    (void)Internal::poseAndCenterPiece( nullptr, pieces._listVertex, pieces._listSkin, region._listPalette, region._unitWorld, unusedHull );
                    listPieceVertex = std::move( pieces._listVertex );
                }
                shared_ptr<Mesh> kept = bCuts ? Internal::makeKeptMesh( *current, *input._skeleton, *input._regionTable, region._regionIndex, cut ) : nullptr;
                if ( kept != nullptr )
                    current = std::move( kept );
                shared_ptr<Mesh> piece;
                if ( listPieceVertex.empty() == false )
                {
                    piece = Mesh::create( MeshCPUAccess::Keep );
                    piece->setVertices( std::move( listPieceVertex ) );
                    MeshCache::initRHIOnWorker( *piece );
                }
                output._listPieceMesh.push_back( std::move( piece ) );
            }
            if ( current != input._mesh )
            {
                MeshCache::initRHIOnWorker( *current );
                output._keptMesh = std::move( current );
            }
            return output;
        }
    };

    SkeletalDismembermentComponent::SkeletalDismembermentComponent( GameObject& owner )
        : Component{ owner }
        , _bTableLoaded{ SW_FALSE }
        , _bRestorePending{ SW_FALSE }
        , _pRegionTable{}
        , _listPiece{}
        , _meshSubscription{}
        , _pIntactMesh{}
        , _pSeveredMesh{}
        , _pCutPlan{}
        , _listSeverBuild{}
        , _bodyHoldRegistration{}
    {
        setCanEverTick( false );
    }

    void SkeletalDismembermentComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadRegionTable();
        _bRestorePending = _listSeveredRegion.empty() == false;
        refreshTicking(); // 되돌린 영역이 있으면 기다린다 — 몸 메시(외형이 합친 것)와 래그돌 바디는 시작 뒤에 선다
    }

    void SkeletalDismembermentComponent::refreshTicking()
    {
        setCanEverTick( _bRestorePending || _listSeverBuild.empty() == false || _listPendingCut.empty() == false );
    }

    void SkeletalDismembermentComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _listSeverBuild.empty() == false || _listPendingCut.empty() == false )
        {
            context.deferPostTickOnComponent( *this, []( SkeletalDismembermentComponent& severing )
            {
                severing.finishSeverBuilds( false );
                severing.severPendingRegions();
            } );
        }
        if ( _bRestorePending == false )
            return;
        const SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        // 몸 메시와 래그돌 바디가 모두 선 뒤에 자른다 — 바디가 서기 전에 떼면 뒤에 선 바디가 다시 켜진 채로 남는다.
        const RagdollComponent* pRagdoll   = getOwner().getComponent<RagdollComponent>();
        const bool              bMeshReady = _bTableLoaded && pUnit != nullptr && pUnit->getMesh() != nullptr && pUnit->getMesh()->hasSkin();
        const bool              bBodyReady = pRagdoll == nullptr || pRagdoll->findPhysicsAsset() == nullptr || pRagdoll->getRagdoll()._listBody.empty() == false;
        if ( bMeshReady && bBodyReady )
        {
            context.deferPostTickOnComponent( *this, []( SkeletalDismembermentComponent& severing )
            { severing.restoreSeveredRegions(); } );
        }
    }

    void SkeletalDismembermentComponent::restoreSeveredRegions()
    {
        GameObject&            owner = getOwner();
        SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit == nullptr || pUnit->getMesh() == nullptr )
            return;
        _bRestorePending = false;
        refreshTicking();
        severCurrentMesh( *pUnit ); // 표보다 먼저 선 메시는 사건 때 자르지 못했다
        // 영역 적용은 이 목록을 건드리지 않아, 표에 없는 영역은 제자리에서 한 번에 뺀다(앞에서부터 한 번씩 불린다).
        VectorUtil::removeIf( _listSeveredRegion, [this, &owner]( const hashed_string& region )
        {
            const optional<uint32> regionIndex = findRegionIndex( region );
            if ( regionIndex.has_value() )
            {
                applySeveredRegion( *regionIndex );
                return false;
            }
            SW_LOG_WARNING_ID( "SkeletalDismemberment.RestoreSkipped", "'%#': the saved severed region '%#' is not in '%#' - it stays whole", owner.getName().c_str(), region.c_str(),
                               _regionTablePath.c_str() );
            return true;
        } );
    }

    void SkeletalDismembermentComponent::onEndPlay()
    {
        _bodyHoldRegistration.reset();
        _listSeverBuild.clear();
        _listPendingCut.clear();
        _pCutPlan.reset();
        destroyPieces();
        Component::onEndPlay();
    }

    void SkeletalDismembermentComponent::destroyPieces()
    {
        GameObjectManager* pManager = findMutableManager();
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
        destroyPieces(); // 짓던 메시는 몸에만 걸린다. 받을 조각이 여기서 사라진다
        for ( size_t pieceIndex = 0; pieceIndex < listRead.size(); ++pieceIndex )
        {
            spawnPiece( listRead[pieceIndex], SpawnedChildKey::make( 0, static_cast<uint32>( pieceIndex ) ), float3{} );
        }
        _listPiece = std::move( listRead );
    }

    void SkeletalDismembermentComponent::spawnPiece( SeveredPiece& inoutPiece, SpawnedChildKey key, const float3& impulse )
    {
        GameObject&                        owner    = getOwner();
        GameObjectManager* const           pManager = findMutableManager();
        const SkeletalMeshComponent* const pUnit    = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pManager == nullptr )
            return;
        StringBuilder<constant::buffer::kMax256> pieceName;
        pieceName.appendFormat( "%#_%#", owner.getName().c_str(), inoutPiece._region.c_str() );
        GameObject*         pPiece = pManager->createGameObject( hashed_string( pieceName.view() ) );
        RigidBodyComponent* pBody  = pPiece != nullptr ? pPiece->addComponent<RigidBodyComponent>() : nullptr;
        MeshComponent*      pDraw  = pPiece != nullptr ? pPiece->addComponent<MeshComponent>() : nullptr;
        // 자른 순간의 포즈로 만든 파생이다(그 메시는 파일이 아니다). 상태에는 셰이프 · 포즈가 실리고 복원이 다시 세워 (이 컴포넌트, 조각 칸 번호)로 짝짓는다.
        if ( pPiece != nullptr )
            recordSpawnedChild( *pPiece, key );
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
        // 메시는 지은 뒤에 걸고 보인다(`finishSeverBuilds`). 메시 id 가 빈 컴포넌트는 머티리얼을 받을 때 기본 도형(큐브)을 걸므로, 메시가 있는지로는 받았는지를 가를 수 없다.
        pDraw->setVisible( false );
        if ( pUnit != nullptr && pUnit->getMaterialPath().empty() == false )
            pDraw->setMaterialPath( pUnit->getMaterialPath().view() );
        else if ( pUnit != nullptr )
            pDraw->setMaterial( pUnit->getMaterial() );
        inoutPiece._object = pPiece->getHandle();
    }

    SpawnStateReset SkeletalDismembermentComponent::resetToSpawnState()
    {
        destroyPieces();
        SkeletalMeshComponent* pUnit  = getOwner().getComponent<SkeletalMeshComponent>();
        shared_ptr<Mesh>       intact = std::move( _pIntactMesh );
        // 목록을 먼저 비운다. 온전한 메시를 걸면 메시 사건(`handleSkinnedMeshResolved`)이 남은 영역으로 그 자리에서 다시 자른다.
        _pIntactMesh.reset();
        _pSeveredMesh.reset();
        _bodyHoldRegistration.reset(); // 온전한 몸은 숨길 까닭이 없다
        _listSeverBuild.clear();
        _listPendingCut.clear();
        _listSeveredRegion.clear();
        _bRestorePending = false;
        refreshTicking();
        if ( intact != nullptr && pUnit != nullptr )
            pUnit->setMesh( std::move( intact ) );
        return SpawnStateReset::Reset;
    }

    void SkeletalDismembermentComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( SkeletalDismembermentComponent, _regionTablePath ) )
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
        // 영역 표는 외형과 같은 공유 캐시의 한 벌이다.
        _pRegionTable = SharedAssetCache<FitTables>::load( _regionTablePath.path() );
        if ( _pRegionTable == nullptr )
        {
            SW_LOG_ERROR_ID( "SkeletalDismemberment.RegionTableCouldNot", "'%#': region table '%#' could not be loaded", getOwnerName().c_str(), _regionTablePath.c_str() );
            return;
        }
        for ( const hashed_string& region : _listSeverableRegion )
        {
            if ( findRegionIndex( region ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "SkeletalDismemberment.SeverableRegionNot", "'%#': severable region '%#' is not in '%#'", getOwnerName().c_str(), region.c_str(),
                                 _regionTablePath.c_str() );
            }
        }
        _bTableLoaded = true;
        prepareCutPlan();
    }

    void SkeletalDismembermentComponent::prepareCutPlan()
    {
        const SkeletalMeshComponent* const pUnit  = getOwner().getComponent<SkeletalMeshComponent>();
        const bool                         bReady = _pRegionTable != nullptr && pUnit != nullptr && pUnit->findSkinSourceMesh() != nullptr && pUnit->hasDataSkeleton();
        // 결정적 실행은 자를 때 그 자리에서 구한다(결과가 같다).
        if ( bReady == false || FrameJob::isBackgroundAvailable() == false )
        {
            _pCutPlan.reset();
            return;
        }
        if ( _pCutPlan != nullptr && _pCutPlan->matches( *pUnit, _pRegionTable.get() ) )
            return;
        SkeletalDismembermentCutPlanTable* const pTable = GameInstanceSubsystem::findSubsystem<SkeletalDismembermentCutPlanTable>();
        if ( pTable != nullptr )
        {
            VectorUtil::removeIf( pTable->_listPlan, []( const weak_ptr<SkeletalDismembermentCutPlan>& shared )
            { return shared.expired(); } );
            for ( const weak_ptr<SkeletalDismembermentCutPlan>& shared : pTable->_listPlan )
            {
                _pCutPlan = shared.lock();
                if ( _pCutPlan != nullptr && _pCutPlan->matches( *pUnit, _pRegionTable.get() ) )
                    return;
            }
        }
        const shared_ptr<SkeletalDismembermentCutPlan> pPlan = make_shared<SkeletalDismembermentCutPlan>();
        pPlan->_mesh                                         = pUnit->findSkinSourceMesh();
        pPlan->_meshContent                                  = pPlan->_mesh->getContentID();
        pPlan->_skeleton                                     = pUnit->getSharedSkeleton().snapshot();
        pPlan->_regionTable                                  = _pRegionTable.snapshot();
        _pCutPlan                                            = pPlan;
        if ( pTable != nullptr )
            pTable->_listPlan.push_back( pPlan );
        GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "DismembermentCutPlan", SW_DELEGATE_LAMBDA( TaskDelegate, [pPlan]()
        { pPlan->run(); } ) );
    }

    const vector<BodyRegionDef>& SkeletalDismembermentComponent::getRegions() const
    {
        static const vector<BodyRegionDef> s_listNoRegion{}; // 표를 받기 전 · 못 받았을 때는 영역 없음이다(자를 곳이 없다)
        return _pRegionTable != nullptr ? _pRegionTable->getRegions() : s_listNoRegion;
    }

    optional<uint32> SkeletalDismembermentComponent::findRegionIndex( const hashed_string& region ) const
    {
        if ( _pRegionTable == nullptr )
            return nullopt; // 표를 받기 전 · 못 받았을 때는 영역이 없다(`getRegions` 와 같다)
        return _pRegionTable->findRegionIndex( region );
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
        SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit != &unit )
            return;
        severCurrentMesh( *pUnit );
        prepareCutPlan();
    }

    void SkeletalDismembermentComponent::severCurrentMesh( SkeletalMeshComponent& unit )
    {
        using Build                = SkeletalDismembermentSeverBuild;
        const bool bHasRegions     = _listSeveredRegion.empty() == false && _pRegionTable != nullptr;
        const bool bNewSkinnedMesh = bHasRegions && unit.getMesh() != nullptr && unit.getMesh() != _pSeveredMesh && unit.getMesh()->hasSkin();
        if ( bNewSkinnedMesh == false )
            return;
        const bool bAlreadyBuilding = VectorUtil::findIf( _listSeverBuild, [&unit]( const shared_ptr<Build>& build )
        { return build->_input._mesh == unit.getMesh(); } ) != nullptr;
        if ( bAlreadyBuilding )
            return;
        _pIntactMesh                            = unit.getMesh();
        const shared_ptr<Build> pBuild          = make_shared<Build>();
        pBuild->_input._mesh                    = _pIntactMesh;
        pBuild->_input._skeleton                = unit.getSharedSkeleton().snapshot();
        pBuild->_input._regionTable             = _pRegionTable.snapshot();
        pBuild->_input._bHidesBody              = true;
        const GameObjectManager* const pManager = getOwner().getManager();
        for ( const hashed_string& name : _listSeveredRegion )
        {
            const optional<uint32> regionIndex = findRegionIndex( name );
            if ( regionIndex.has_value() == false )
                continue;
            Build::Region region;
            region._regionIndex = *regionIndex;
            for ( const SeveredPiece& piece : _listPiece )
            {
                if ( piece._region != name || SkeletalDismembermentComponentInternal::findHiddenPieceDraw( pManager, piece._object ) == nullptr )
                    continue;
                region._piece       = piece._object;
                region._listPalette = piece._listPalette;
                region._unitWorld   = piece._unitWorld;
                break;
            }
            pBuild->_input._listRegion.push_back( std::move( region ) );
        }
        launchSeverBuild( pBuild, unit );
    }

    void SkeletalDismembermentComponent::handleFatalHit( const HitInfo& hit )
    {
        if ( _bTableLoaded == false )
            return;
        // 맞은 래그돌 바디 → 그 뼈 → 영역.
        const RagdollComponent* pRagdoll  = getOwner().getComponent<RagdollComponent>();
        const PhysicsAsset*     pAsset    = pRagdoll != nullptr ? pRagdoll->findPhysicsAsset() : nullptr;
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
        const GameObjectManager*           pManager = getOwner().getManager();
        const SkeletalMeshComponent* const pUnit    = getOwner().getComponent<SkeletalMeshComponent>();
        if ( findRegionIndex( region ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "SkeletalDismemberment.SeverUnknownRegion", "'%#': cannot sever region '%#' - it is not in '%#'", getOwnerName().c_str(), region.c_str(),
                             _regionTablePath.c_str() );
            return false;
        }
        const bool bCannotSever = pManager == nullptr || pUnit == nullptr || pUnit->getMesh() == nullptr || pUnit->getMesh()->hasSkin() == false;
        // 연령 설정은 모습만 막는다 — 다리 부서짐 · 죽음 같은 규칙은 부르는 쪽이 그대로 정한다.
        if ( bCannotSever || GameplayUserSettingVariables::isGoreEnabled() == false )
            return false;
        if ( VectorUtil::contains( _listSeveredRegion, region ) || VectorUtil::containsBy<&PendingCut::_region>( _listPendingCut, region ) )
            return false;
        static const hashed_string s_dismembermentRule( "content.dismemberment" );
        if ( ContentRulesComponent::isRuleOn( pManager, s_dismembermentRule ) == false )
            return false; // 연출만 끈다 — 치명 판정과 래그돌은 그대로다

        PendingCut cut;
        cut._region  = region;
        cut._impulse = impulse;
        _listPendingCut.push_back( std::move( cut ) );
        severPendingRegions();
        return VectorUtil::contains( _listSeveredRegion, region ) || VectorUtil::containsBy<&PendingCut::_region>( _listPendingCut, region );
    }

    void SkeletalDismembermentComponent::severPendingRegions()
    {
        while ( _listPendingCut.empty() == false && pollCutReady() )
        {
            const PendingCut cut = std::move( _listPendingCut.front() );
            VectorUtil::removeAt( _listPendingCut, 0 );
            severNow( cut );
        }
        refreshTicking();
    }

    bool SkeletalDismembermentComponent::pollCutReady()
    {
        finishSeverBuilds( false );
        const SkeletalMeshComponent* const pUnit           = getOwner().getComponent<SkeletalMeshComponent>();
        const bool                         bHasSkinnedMesh = pUnit != nullptr && pUnit->getMesh() != nullptr && pUnit->getMesh()->hasSkin();
        if ( bHasSkinnedMesh == false )
            return false; // 되돌린 몸은 메시가 시작 뒤에 선다
        // 결정적 실행 · 리플레이는 기다리지 않는다. 조각 바디가 시뮬레이션에 들어, 워커 속도가 정한 틱에 자르면 기록과 재생이 갈린다(`ControlSystem::makeFrameBudget` 과 같은 까닭).
        const GameObjectManager* const pManager = getOwner().getManager();
        const ControlSystem* const     pControl = pManager != nullptr ? ControlSystem::find( *pManager ) : nullptr;
        const bool                     bReplay  = pControl != nullptr && pControl->isReplayActive();
        if ( bReplay || FrameJob::isBackgroundAvailable() == false )
            return true;
        if ( _listSeverBuild.empty() == false || _bRestorePending )
            return false;
        prepareCutPlan();
        return _pCutPlan == nullptr || _pCutPlan->_bDone.load( std::memory_order_acquire );
    }

    void SkeletalDismembermentComponent::severNow( const PendingCut& request )
    {
        using Internal                           = SkeletalDismembermentComponentInternal;
        SkeletalMeshComponent* const pUnit       = getOwner().getComponent<SkeletalMeshComponent>();
        const optional<uint32>       regionIndex = findRegionIndex( request._region );
        if ( pUnit == nullptr || regionIndex.has_value() == false )
            return; // 기다리는 사이에 영역 표가 바뀌었다

        SW_PROFILE_SCOPE( "Dismemberment.Sever" );
        // 1) 어디를 자를지 정한다. 미리 구한 계획이 지금 몸의 것이면 쓰고, 없으면(결정적 실행 · 리플레이) 그 자리에서 구한다(같은 값이다). 두 번째 절단은 앞 절단이 남긴 몸에서 자른다.
        finishSeverBuilds( true );
        const shared_ptr<Mesh>      mesh        = pUnit->getMesh();
        shared_ptr<const Skeleton>  skeleton    = pUnit->getSharedSkeleton().snapshot();
        shared_ptr<const FitTables> regionTable = _pRegionTable.snapshot();
        const bool                  bPlanned    = _pCutPlan != nullptr && _pCutPlan->_bDone.load( std::memory_order_acquire ) && _pCutPlan->matches( *pUnit, regionTable.get() );
        DismemberResult             cut         = bPlanned ? _pCutPlan->_listCut[*regionIndex] : Internal::WeldedBody::make( *mesh, *skeleton, *regionTable ).cutRegion( *regionIndex );
        if ( cut._listTriangleSevered.empty() )
            return;
        if ( _pIntactMesh == nullptr )
            _pIntactMesh = mesh; // 처음 자를 때만 — 다음 영역은 이미 자른 몸에서 자른다

        // 2) 떨어진 조각: 현재 포즈로 스키닝하고, 그 정점의 볼록 껍질로 강체를 만든다. 포즈는 되돌린 뒤 메시를 다시 만들려고 함께 둔다.
        //    몸 메시를 바꾸기 전에 읽는다. 바꾸면 군중 묶음을 떠나 팔레트가 묶음의 지금 포즈가 아니라 묶이기 전의 제 포즈로 돌아간다.
        Internal::SeverPieces pieces;
        Internal::appendSide( *mesh, cut, true, pieces._listVertex, pieces._listSkin );
        SeveredPiece piece;
        piece._region      = request._region;
        piece._listPalette = pUnit->getSkinPalette();
        piece._unitWorld   = pUnit->getWorldMatrix();
        PhysicsShapeDesc3D hull;
        piece._center        = Internal::poseAndCenterPiece( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), pieces._listVertex, pieces._listSkin, piece._listPalette, piece._unitWorld, hull );
        piece._listHullPoint = std::move( hull._listPoint );
        spawnPiece( piece, SpawnedChildKey::make( 0, static_cast<uint32>( _listPiece.size() ) ), request._impulse ); // 조각 목록은 뒤에 붙고 통째로만 비워, 칸 번호가 안정 정체다

        // 3) 남은 몸과 조각의 메시를 짓는다. 시뮬레이션에 드는 것(조각 바디 · 래그돌 · 피)은 이 호출에서 끝나고, 그림만 워커에서 지어 뒤 프레임에 함께 바꾼다. 그동안은 자르기 전의 몸이 보인다.
        SkeletalDismembermentSeverBuild::Region region;
        region._regionIndex                                      = *regionIndex;
        region._cut                                              = std::move( cut );
        region._piece                                            = piece._object;
        region._listPieceVertex                                  = std::move( pieces._listVertex );
        const shared_ptr<SkeletalDismembermentSeverBuild> pBuild = make_shared<SkeletalDismembermentSeverBuild>();
        pBuild->_input._mesh                                     = mesh;
        pBuild->_input._skeleton                                 = std::move( skeleton );
        pBuild->_input._regionTable                              = std::move( regionTable );
        pBuild->_input._listRegion.push_back( std::move( region ) );

        _listPiece.push_back( std::move( piece ) );
        applySeveredRegion( *regionIndex );
        _listSeveredRegion.push_back( request._region );
        launchSeverBuild( pBuild, *pUnit );
    }

    void SkeletalDismembermentComponent::launchSeverBuild( const shared_ptr<SkeletalDismembermentSeverBuild>& pBuild, SkeletalMeshComponent& unit )
    {
        _listSeverBuild.push_back( pBuild );
        if ( FrameJob::isBackgroundAvailable() == false )
        {
            finishSeverBuilds( true ); // 결정적 실행 · 워커 없음: 그 자리에서 짓고 건다
            return;
        }
        if ( pBuild->_input._bHidesBody )
        {
            static constexpr AnimationPhaseTaskTable kHoldTask = AnimationPhaseTaskTable::makeWithoutPhases<&SkeletalDismembermentComponent::isPhaseTaskRequestingFrame>()
                                                                     .with<&AnimationPhaseTaskTable::_assetsReady, &SkeletalDismembermentComponent::isBodyReady>();
            _bodyHoldRegistration                              = unit.registerAnimationPhaseTask( kHoldTask, *this );
            unit.markAnimationAssetsPending();
        }
        GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "DismembermentSeverBuild", SW_DELEGATE_LAMBDA( TaskDelegate, [pBuild]()
        {
            pBuild->_output = SkeletalDismembermentSeverBuild::build( pBuild->_input );
            pBuild->_bDone.store( true, std::memory_order_release );
        } ) );
        refreshTicking();
    }

    bool SkeletalDismembermentComponent::isBodyReady() const
    {
        return VectorUtil::findIf( _listSeverBuild, []( const shared_ptr<SkeletalDismembermentSeverBuild>& build )
        { return build->_input._bHidesBody; } ) == nullptr;
    }

    void SkeletalDismembermentComponent::finishSeverBuilds( bool bBuildNow )
    {
        using Build = SkeletalDismembermentSeverBuild;
        // 먼저 내려놓는다. 몸 메시를 걸면 메시 사건이 이 컴포넌트로 다시 들어온다.
        const vector<shared_ptr<Build>> listFinished = VectorUtil::extractIf( _listSeverBuild, [bBuildNow]( const shared_ptr<Build>& build )
        { return bBuildNow || build->_bDone.load( std::memory_order_acquire ); } );
        if ( listFinished.empty() )
            return;
        SkeletalMeshComponent* const pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        for ( const shared_ptr<Build>& pBuild : listFinished )
        {
            // 끝나지 않았으면 기다리지 않고 이 스레드가 같은 입력으로 짓는다(워커의 것은 버린다). 결정적 실행 · 리플레이에서만 온다.
            const Build::Input& input  = pBuild->_input;
            const Build::Output output = pBuild->_bDone.load( std::memory_order_acquire ) ? pBuild->_output : Build::build( input );
            for ( size_t regionIndex = 0; regionIndex < input._listRegion.size(); ++regionIndex )
            {
                MeshComponent* const pDraw = SkeletalDismembermentComponentInternal::findHiddenPieceDraw( getOwner().getManager(), input._listRegion[regionIndex]._piece );
                if ( pDraw == nullptr || output._listPieceMesh[regionIndex] == nullptr )
                    continue;
                pDraw->setMesh( output._listPieceMesh[regionIndex] );
                pDraw->setVisible( true );
            }
            // 그사이 다른 몸을 받았으면(옷 갈아입기) 걸지 않는다. 그 몸은 메시 사건이 모든 영역을 자른다(`severCurrentMesh`). 먼 군중의 VAT 를 그리는 중이면 원본 자리를 바꿔 군중에서 뺀다.
            if ( pUnit == nullptr || pUnit->findSkinSourceMesh() != input._mesh )
                continue;
            _pSeveredMesh = output._keptMesh != nullptr ? output._keptMesh : input._mesh;
            if ( output._keptMesh != nullptr )
                pUnit->setSkinSourceMesh( output._keptMesh );
        }
        if ( isBodyReady() )
            _bodyHoldRegistration.reset();
        refreshTicking();
    }

    void SkeletalDismembermentComponent::applySeveredRegion( uint32 regionIndex )
    {
        GameObject&          owner  = getOwner();
        const hashed_string& region = getRegions()[regionIndex]._name;
        // 4) 그 영역 뼈의 래그돌 바디를 끈다. 보이지 않는 바디가 남아 부딪히지 않게 하려는 것이다.
        RagdollComponent* pRagdoll = owner.getComponent<RagdollComponent>();
        if ( pRagdoll != nullptr )
            pRagdoll->detachBoneBodies( getRegions()[regionIndex]._listBone );

        // 5) 표면 상태: 잘린 영역에 피를 올린다 — 외형의 한 벌에(그래야 머티리얼로 올라간다). 외형 영역은 몸 피팅 표 순서라 절단 표와 같은 표여야 한다.
        CharacterAppearanceComponent* pAppearance = owner.getComponent<CharacterAppearanceComponent>();
        CharacterSurfaceState*        pSurface    = pAppearance != nullptr && pAppearance->surface().isActive() ? &pAppearance->surface().getState() : nullptr;
        if ( pSurface == nullptr || pSurface->getRegionCount() != static_cast<uint32>( getRegions().size() ) )
        {
            SW_LOG_ERROR_ID( "SkeletalDismemberment.AppearanceSurfaceMissing",
                             "'%#': no appearance surface state with the %# regions of '%#' - give the appearance _surfaceChannelsPath and the body the same fitTables (the blood of '%#' is not shown)",
                             owner.getName().c_str(), static_cast<uint32>( getRegions().size() ), _regionTablePath.c_str(), region.c_str() );
        }
        else if ( ContentRulesComponent::isBloodShown( getOwner().getManager() ) )
        {
            (void)pSurface->setRegionValue( regionIndex, _severedSurfaceChannel, 1.0f );
        }
    }
} // namespace sw
