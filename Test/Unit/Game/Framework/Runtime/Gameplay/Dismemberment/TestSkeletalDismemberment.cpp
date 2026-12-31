#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindTarget.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/DismemberResult.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/InfectedComponent.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Rendering/Graphics/HeldWorkers.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Character/Control/ReplayBodyTestUtil.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Survival/InfectedComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Instance/GameInstanceTestAccess.h"

SW_TEST_FILE_BEGIN( TestSkeletalDismemberment )

using namespace sw;

namespace
{
    struct SkeletalDismembermentTestUtil
    {
        /** @brief 필수 칸 `_severedSurfaceChannel` 을 채웁니다 — 시작할 때도 뜬 상태를 되돌릴 때도 본다. */
        static void fillSeveredChannel( SkeletalDismembermentComponent& severing )
        {
            test::ReflectedFieldRead::edit<hashed_string>( severing, "_severedSurfaceChannel" ) = hashed_string( "Blood" );
        }

        /** @brief 띠 하나입니다 — 정점 0 ~ 3 은 영역 0, 4 · 5 는 영역 1 입니다. 삼각형 넷 중 마지막만 영역 1 의 정점이 둘입니다. */
        static AppearanceGeometry makeStrip()
        {
            AppearanceGeometry geometry;
            for ( uint32 row = 0; row < 3; ++row )
            {
                for ( uint32 column = 0; column < 2; ++column )
                {
                    geometry._listPosition.push_back( float3{ static_cast<float32>( column ), static_cast<float32>( row ), 0.0f } );
                    geometry._listNormal.push_back( float3{ 0.0f, 0.0f, -1.0f } );
                    geometry._listUV.push_back( float2{ 0.0f, 0.0f } );
                }
            }
            geometry._listIndex = { 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4 };
            return geometry;
        }

        /** @brief 띠를 푼 스킨 메시입니다 — 정점 4 · 5 가 손 본이다. */
        static shared_ptr<Mesh> makeBodyMesh()
        {
            const AppearanceGeometry strip = makeStrip();
            vector<MeshVertex>       listVertex;
            vector<MeshSkinVertex>   listSkin;
            for ( const uint32 index : strip._listIndex )
            {
                MeshVertex vertex{};
                vertex._arrPosition[0] = strip._listPosition[index]._x;
                vertex._arrPosition[1] = strip._listPosition[index]._y;
                vertex._arrNormal[2]   = -1.0f;
                listVertex.push_back( vertex );
                MeshSkinVertex skin{};
                skin._arrJoint[0]  = index >= 4 ? uint16{ 1 } : uint16{ 0 };
                skin._arrWeight[0] = 1.0f;
                listSkin.push_back( skin );
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            mesh->setVertices( std::move( listVertex ) );
            SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 2u ) ) );
            return mesh;
        }

        /** @brief 몸 삼각형 하나(본 0)와 닫힌 상자(0.2 m) @p limbCount 개(본 1 부터 차례로, 1 m 간격)의 스킨 메시입니다. 상자를 자르면 조각이 부피 있는 볼록 껍질이 된다. */
        static shared_ptr<Mesh> makeBoxHandMesh( uint16 limbCount = 1 )
        {
            vector<MeshVertex>     listVertex;
            vector<MeshSkinVertex> listSkin;
            const auto             addCorner = [&listVertex, &listSkin]( const float3& position, uint16 joint )
            {
                MeshVertex vertex{};
                vertex.setPosition( position );
                vertex._arrNormal[1]   = 1.0f;
                listVertex.push_back( vertex );
                MeshSkinVertex skin{};
                skin._arrJoint[0]  = joint;
                skin._arrWeight[0] = 1.0f;
                listSkin.push_back( skin );
            };
            addCorner( float3{ -1.0f, 0.0f, 0.0f }, 0 );
            addCorner( float3{ -1.0f, 0.0f, 1.0f }, 0 );
            addCorner( float3{ -0.5f, 0.0f, 0.0f }, 0 );
            constexpr float32 kHalf = 0.1f;
            float3            arrCorner[8];
            for ( uint32 corner = 0; corner < 8; ++corner )
            {
                arrCorner[corner] = float3{ ( corner & 1u ) != 0 ? kHalf : -kHalf, ( corner & 2u ) != 0 ? kHalf : -kHalf, ( corner & 4u ) != 0 ? kHalf : -kHalf };
            }
            constexpr uint32 kArrBoxIndex[36] = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
            for ( uint16 limb = 0; limb < limbCount; ++limb )
            {
                for ( const uint32 index : kArrBoxIndex )
                {
                    addCorner( arrCorner[index] + float3{ static_cast<float32>( limb ), 0.0f, 0.0f }, static_cast<uint16>( limb + 1u ) );
                }
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            mesh->setVertices( std::move( listVertex ) );
            SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( limbCount + 1u ) ) );
            return mesh;
        }

        /** @brief 손 · 발 상자가 달린 몸에 LOD 0 과 같은 낮은 단계 하나를 붙인 것입니다. */
        static shared_ptr<Mesh> makeTwoLimbMeshWithLOD()
        {
            shared_ptr<Mesh> mesh = makeBoxHandMesh( 2 );
            MeshLODLevel     level;
            level._listVertex     = mesh->getCPUView().getVertices();
            level._listIndex      = mesh->getIndices();
            level._listSkinVertex = mesh->getSkinVertices();
            level._error          = 0.1f;
            SW_EXPECT_TRUE( mesh->setLODs( vector<MeshLODLevel>{ level } ) );
            return mesh;
        }

        template <typename T>
        static bool isSameBytes( const vector<T>& lhs, const vector<T>& rhs )
        {
            return lhs.size() == rhs.size() && Memory::compare( lhs.data(), rhs.data(), lhs.size() * sizeof( T ) ) == 0;
        }

        /** @brief 두 메시의 정점 · 인덱스 · 스킨이 낮은 단계까지 비트로 같으면 true 입니다. */
        static bool isSameMesh( const Mesh& lhs, const Mesh& rhs )
        {
            const bool bSameVertex = isSameBytes( lhs.getCPUView().getVertices(), rhs.getCPUView().getVertices() ) && isSameBytes( lhs.getCPUView().getLODVertices(), rhs.getCPUView().getLODVertices() );
            const bool bSameIndex  = isSameBytes( lhs.getIndices(), rhs.getIndices() ) && isSameBytes( lhs.getLODIndices(), rhs.getLODIndices() );
            const bool bSameSkin   = isSameBytes( lhs.getSkinVertices(), rhs.getSkinVertices() ) && isSameBytes( lhs.getLODSkinVertices(), rhs.getLODSkinVertices() );
            return bSameVertex && bSameIndex && bSameSkin;
        }

        /** @brief 손 · 발 영역 표를 쓰고 그 에셋 id 를 돌려줍니다. */
        static string writeTwoLimbTable( const test::ScopedScratchDomain& domain )
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.fit.xml" ), R"(<FitTables><Region name="Hand" bones="hand" minWeight="0.5"/><Region name="Foot" bones="foot" minWeight="0.5"/></FitTables>)" ).has_value() );
            return test::ScopedScratchDomain::makeID( "body.fit.xml" ).str();
        }

        /** @brief @p manager 에 몸을 세우고 시작해 @p whole 을 입힙니다. */
        static SkeletalDismembermentComponent* makeBody( GameObjectManager& manager, const string& tableID, const shared_ptr<Mesh>& whole )
        {
            shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
            (void)skeleton->addBone( hashed_string( "spine" ), -1, BoneTransform{} );
            (void)skeleton->addBone( hashed_string( "hand" ), 0, BoneTransform{} );
            (void)skeleton->addBone( hashed_string( "foot" ), 0, BoneTransform{} );
            GameObject*                     pBody = manager.createGameObject( hashed_string( "Body" ) );
            SkeletalMeshComponent*          pUnit = pBody->addComponent<SkeletalMeshComponent>();
            SkeletalDismembermentComponent* pCut  = pBody->addComponent<SkeletalDismembermentComponent>();
            fillSeveredChannel( *pCut );
            pCut->setRegionTablePath( tableID );
            manager.beginPlay();
            pUnit->setSkeleton( skeleton );
            pUnit->setSkinSourceMesh( whole );
            return pCut;
        }

        /** @brief 워커의 일을 끝내고 한 프레임 돌기를 @p frameCount 번 합니다. 절단 하나가 두 프레임이다(메시 걸기와 새 몸의 계획 내기 → 다음 절단). */
        static void finishFrames( GameObjectManager& manager, size_t frameCount )
        {
            for ( size_t frame = 0; frame < frameCount; ++frame )
            {
                GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup().finishPendingAssetJobs();
                manager.update( GameSeconds{ 1.0f / 60.0f } );
            }
        }

        /** @brief 자른 뒤의 몸 · 조각 메시(자른 차례)와 조각의 값입니다. */
        struct SeveredBodyResult
        {
            shared_ptr<Mesh>                                     _body{};
            vector<shared_ptr<Mesh>>                             _listPieceMesh{};
            vector<SkeletalDismembermentComponent::SeveredPiece> _listPiece{};
        };

        /**
         * @brief @p listRegion 을 차례로 자르고 메시가 다 걸린 결과입니다.
         * @param bFinishNow true 면 결정적 실행이라 그 자리에서 짓고, false 면 워커가 자르기 계획과 메시를 짓는다.
         */
        static SeveredBodyResult sever( const string& tableID, const shared_ptr<Mesh>& whole, const vector<hashed_string>& listRegion, bool bFinishNow )
        {
            const test::ScopedDeterministicRunPolicy  policy{ bFinishNow };
            const AssetManager::LoadJobGroup&         loadJobs = GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup();
            GameObjectManager                         manager;
            SkeletalDismembermentComponent* const     pCut  = makeBody( manager, tableID, whole );
            const SkeletalMeshComponent* const        pUnit = pCut->getOwner().getComponent<SkeletalMeshComponent>();
            SW_EXPECT_EQUAL( bFinishNow == false, FrameJob::isBackgroundAvailable() );
            loadJobs.finishPendingAssetJobs(); // 워커 갈래는 미리 구한 계획으로 자른다
            for ( const hashed_string& region : listRegion )
            {
                SW_EXPECT_TRUE( pCut->severRegion( region, float3{} ) );
            }
            if ( bFinishNow == false )
            {
                if ( listRegion.size() == 1 ) // 둘째 절단은 앞의 것이 걸린 뒤에 자른다
                {
                    SW_EXPECT_TRUE( pUnit->getMesh() == whole );
                    SW_EXPECT_FALSE( findPieceDraw( manager, pCut->getPieces().back() )->isVisible() );
                }
                finishFrames( manager, listRegion.size() * 2 );
            }
            SeveredBodyResult result = readResult( manager, *pCut );
            manager.endPlay();
            return result;
        }

        /** @brief 지금 몸 · 조각의 메시와 값입니다. 조각은 모두 보여야 한다. */
        static SeveredBodyResult readResult( const GameObjectManager& manager, const SkeletalDismembermentComponent& severing )
        {
            SeveredBodyResult result;
            result._body      = severing.getOwner().getComponent<SkeletalMeshComponent>()->getMesh();
            result._listPiece = severing.getPieces();
            for ( const SkeletalDismembermentComponent::SeveredPiece& piece : result._listPiece )
            {
                const MeshComponent* const pDraw = findPieceDraw( manager, piece );
                SW_EXPECT_TRUE( pDraw->isVisible() );
                result._listPieceMesh.push_back( pDraw->getMesh() );
            }
            return result;
        }

        /** @brief 두 결과의 몸 · 조각이 비트로 같은지 봅니다. */
        static void expectSameResult( const SeveredBodyResult& expected, const SeveredBodyResult& actual )
        {
            SW_EXPECT_TRUE( isSameMesh( *expected._body, *actual._body ) );
            SW_EXPECT_EQUAL( expected._listPiece.size(), actual._listPiece.size() );
            for ( size_t pieceIndex = 0; pieceIndex < expected._listPiece.size() && pieceIndex < actual._listPiece.size(); ++pieceIndex )
            {
                SW_EXPECT_TRUE( isSameMesh( *expected._listPieceMesh[pieceIndex], *actual._listPieceMesh[pieceIndex] ) );
                SW_EXPECT_TRUE( Memory::compare( &expected._listPiece[pieceIndex]._center, &actual._listPiece[pieceIndex]._center, sizeof( float3 ) ) == 0 );
                SW_EXPECT_TRUE( isSameBytes( expected._listPiece[pieceIndex]._listHullPoint, actual._listPiece[pieceIndex]._listHullPoint ) );
            }
        }

        static const MeshComponent* findPieceDraw( const GameObjectManager& manager, const SkeletalDismembermentComponent::SeveredPiece& piece )
        {
            return manager.resolveGameObject( piece._object )->getComponent<MeshComponent>();
        }

        /** @brief @p mesh 를 임시 도메인의 `.mesh` 로 쓰고 그 에셋 id 를 돌려줍니다. */
        static string writeMesh( const test::ScopedScratchDomain& domain, const utf8* pFileName, const Mesh& mesh )
        {
            MeshAssetData data{};
            data._listVertex     = mesh.getCPUView().getVertices();
            data._listIndex      = mesh.getIndices();
            data._listSkinVertex = mesh.getSkinVertices();
            data._skinBinding    = mesh.getSkinBinding();
            vector<uint8> bytes;
            MeshAssetFormatTestAccess::makeBytes( data, bytes );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), bytes ).has_value() );
            return test::ScopedScratchDomain::makeID( pFileName ).str();
        }
    };

    /** @brief 세이브 슬롯이 메모리 저장소인 게임 인스턴스입니다. 기동하지 않고 리플레이 키 찍기 · 되돌리기만 쓴다(활성 씬은 테스트의 지역 씬 매니저). */
    class DismembermentKeyTestGame final : public GameInstance
    {
    public:
        explicit DismembermentKeyTestGame( MemoryLocalStoreBackend& database )
            : GameInstance( make_unique<LocalStoreSubsystem>( make_unique<test::ImmediateLocalStore>( &database, LocalSealContext{} ) ) )
        {
        }
    };
} // namespace

/** @brief [SkeletalDismembermentTest] 정점 둘 이상이 잘라 낼 영역이면 그 삼각형이 떨어진 조각이고, 나머지는 남은 몸이다 */
SW_TEST_CASE( SkeletalDismembermentTest, TriangleWithTwoSeveredVerticesGoesWithThePiece )
{
    const AppearanceGeometry strip         = SkeletalDismembermentTestUtil::makeStrip();
    const uint16             arrRegion[6]  = { 0, 0, 0, 0, 1, 1 };
    const uint16             severedRegion = 1;
    DismemberResult          result;
    SW_REQUIRE_TRUE( DismemberResult::severRegions( strip, vector_reference<const uint16>{ arrRegion, 6 }, vector_reference<const uint16>{ &severedRegion, 1 }, result ) );
    SW_REQUIRE_EQUAL( size_t{ 4 }, result._listTriangleSevered.size() );
    SW_EXPECT_TRUE( result._listTriangleSevered[0] == SW_FALSE );
    SW_EXPECT_TRUE( result._listTriangleSevered[1] == SW_FALSE );
    SW_EXPECT_TRUE( result._listTriangleSevered[2] == SW_FALSE );
    SW_EXPECT_TRUE( result._listTriangleSevered[3] == SW_TRUE );
}

/** @brief [SkeletalDismembermentTest] 잘라 낼 영역의 삼각형이 없으면 false 이고 남은 몸이 원본이다 */
SW_TEST_CASE( SkeletalDismembermentTest, NothingToSeverReturnsFalse )
{
    const AppearanceGeometry strip         = SkeletalDismembermentTestUtil::makeStrip();
    const uint16             arrRegion[6]  = { 0, 0, 0, 0, 1, 1 };
    const uint16             severedRegion = 7;
    DismemberResult          result;
    SW_EXPECT_FALSE( DismemberResult::severRegions( strip, vector_reference<const uint16>{ arrRegion, 6 }, vector_reference<const uint16>{ &severedRegion, 1 }, result ) );
    SW_EXPECT_EQUAL( strip._listIndex.size(), result._remaining._listIndex.size() );
}

/** @brief [SkeletalDismembermentTest] 자른 적이 없는 몸(갓 스폰)은 되돌려도 몸 메시 · 잘린 영역 · 조각이 그대로다 — 풀이 처음 만든 인스턴스로 계약을 확인할 때 아무것도 바꾸지 않는다 */
SW_TEST_CASE( SkeletalDismembermentTest, IntactBodyIsUnchangedBySpawnStateReset )
{
    GameObjectManager               manager;
    GameObject*                     pObject = manager.createGameObject( hashed_string( "Skeleton" ) );
    SkeletalMeshComponent*          pUnit   = pObject->addComponent<SkeletalMeshComponent>();
    SkeletalDismembermentComponent* pCut    = pObject->addComponent<SkeletalDismembermentComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pCut != nullptr );
    const Mesh* pBody = pUnit->getMesh().get();

    SW_EXPECT_TRUE( pCut->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_TRUE( pUnit->getMesh().get() == pBody );
    SW_EXPECT_TRUE( pCut->getSeveredRegions().empty() );
    SW_EXPECT_TRUE( pCut->getPieces().empty() );
}

/** @brief [SkeletalDismembermentTest] 워커가 지은 몸(낮은 상세 단계 포함) · 조각 메시와 조각의 껍질 · 중심이 그 자리에서 지은 것과 비트로 같다. 걸리기 전에는 온전한 몸을 그리고 조각은 숨어 있다 */
SW_TEST_CASE( SkeletalDismembermentTest, WorkerBuiltMeshesMatchTheInlineOnes )
{
    using Util = SkeletalDismembermentTestUtil;
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다
    const test::ScopedScratchDomain domain;
    const string                    tableID = Util::writeTwoLimbTable( domain );
    const shared_ptr<Mesh>          whole   = Util::makeTwoLimbMeshWithLOD();
    const vector<hashed_string>     listRegion{ hashed_string( "Hand" ) };

    const Util::SeveredBodyResult inlineBuilt = Util::sever( tableID, whole, listRegion, true );
    SW_REQUIRE_TRUE( inlineBuilt._body != whole );
    SW_EXPECT_EQUAL( whole->getIndexCount() - 36u, inlineBuilt._body->getIndexCount() ); // 손 상자의 삼각형 12 개
    SW_EXPECT_EQUAL( size_t{ 1 }, inlineBuilt._body->getLODs().size() );
    Util::expectSameResult( inlineBuilt, Util::sever( tableID, whole, listRegion, false ) );
}

/** @brief [SkeletalDismembermentTest] 앞 절단의 메시가 걸리기 전에 다른 영역을 잘라도(한 폭발이 팔과 다리를 함께 뗀다) 차례로 그 자리에서 자른 것과 비트로 같다 */
SW_TEST_CASE( SkeletalDismembermentTest, SecondSeverBeforeTheFirstIsShownMatchesInline )
{
    using Util = SkeletalDismembermentTestUtil;
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다
    const test::ScopedScratchDomain domain;
    const string                    tableID = Util::writeTwoLimbTable( domain );
    const shared_ptr<Mesh>          whole   = Util::makeTwoLimbMeshWithLOD();
    const vector<hashed_string>     listRegion{ hashed_string( "Hand" ), hashed_string( "Foot" ) };

    const Util::SeveredBodyResult inlineBuilt = Util::sever( tableID, whole, listRegion, true );
    SW_EXPECT_EQUAL( 3u, inlineBuilt._body->getIndexCount() ); // 몸 삼각형 하나만 남는다
    Util::expectSameResult( inlineBuilt, Util::sever( tableID, whole, listRegion, false ) );
}

/** @brief [SkeletalDismembermentTest] 메시를 짓는 중에 풀로 돌아간 몸은 뒤늦게 끝난 결과를 받지 않는다 — 온전한 몸 그대로다 */
SW_TEST_CASE( SkeletalDismembermentTest, ResetWhileBuildingKeepsTheWholeBody )
{
    using Util = SkeletalDismembermentTestUtil;
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다
    const test::ScopedDeterministicRunPolicy policy{ false };
    const test::ScopedScratchDomain          domain;
    const string                             tableID = Util::writeTwoLimbTable( domain );
    const shared_ptr<Mesh>                   whole   = Util::makeTwoLimbMeshWithLOD();
    GameObjectManager                        manager;
    SkeletalDismembermentComponent* const    pCut = Util::makeBody( manager, tableID, whole );
    GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup().finishPendingAssetJobs();
    {
        const test::HeldWorkers held;
        SW_REQUIRE_TRUE( pCut->severRegion( hashed_string( "Hand" ), float3{} ) );
        SW_REQUIRE_TRUE( pCut->severRegion( hashed_string( "Foot" ), float3{} ) ); // 앞 메시를 기다린다
        SW_EXPECT_EQUAL( size_t{ 1 }, pCut->getPieces().size() );
        SW_EXPECT_TRUE( pCut->resetToSpawnState() == SpawnStateReset::Reset );
    }
    Util::finishFrames( manager, 4 );
    SW_EXPECT_TRUE( pCut->getSeveredRegions().empty() );
    SW_EXPECT_TRUE( pCut->getOwner().getComponent<SkeletalMeshComponent>()->getMesh() == whole );
    SW_EXPECT_TRUE( pCut->getPieces().empty() );
    manager.endPlay();
}

/** @brief [SkeletalDismembermentTest] 결함: 자르기 계획이 서기 전의 절단은 게임 스레드가 용접을 그 자리에서 했다(수십 ms) — 워커가 계획을 끝낼 때까지 줄을 서고, 결과는 그 자리에서 자른 것과 비트로 같다 */
SW_TEST_CASE( SkeletalDismembermentTest, SeverWaitsForTheWorkerPlan )
{
    using Util = SkeletalDismembermentTestUtil;
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다
    const test::ScopedScratchDomain          domain;
    const string                             tableID     = Util::writeTwoLimbTable( domain );
    const shared_ptr<Mesh>                   whole       = Util::makeTwoLimbMeshWithLOD();
    const Util::SeveredBodyResult            inlineBuilt = Util::sever( tableID, whole, { hashed_string( "Hand" ), hashed_string( "Foot" ) }, true );
    const test::ScopedDeterministicRunPolicy policy{ false };
    GameObjectManager                        manager;
    SkeletalDismembermentComponent*          pCut{ nullptr };
    {
        const test::HeldWorkers held; // 계획이 끝나지 않는다
        pCut = Util::makeBody( manager, tableID, whole );
        SW_EXPECT_TRUE( pCut->severRegion( hashed_string( "Hand" ), float3{} ) );
        SW_EXPECT_TRUE( pCut->severRegion( hashed_string( "Foot" ), float3{} ) );
        SW_EXPECT_FALSE( pCut->severRegion( hashed_string( "Hand" ), float3{} ) ); // 이미 줄에 섰다
        SW_EXPECT_TRUE( pCut->getSeveredRegions().empty() );
        SW_EXPECT_TRUE( pCut->getPieces().empty() );
    }
    Util::finishFrames( manager, 5 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pCut->getSeveredRegions().size() );
    Util::expectSameResult( inlineBuilt, Util::readResult( manager, *pCut ) );
    manager.endPlay();
}

/** @brief [SkeletalDismembermentTest] 결함: 잘린 몸이 새 메시를 받으면 게임 스레드가 영역마다 용접하고 잘랐다(수십 ms) — 워커가 자르는 동안 몸을 숨기고(잘린 팔이 되살아나 보이지 않는다), 다 자르면 다시 보인다 */
SW_TEST_CASE( SkeletalDismembermentTest, NewBodyMeshIsCutOnAWorkerWhileHidden )
{
    using Util = SkeletalDismembermentTestUtil;
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다
    const test::ScopedDeterministicRunPolicy policy{ false };
    const test::ScopedScratchDomain          domain;
    const string                             tableID = Util::writeTwoLimbTable( domain );
    GameObjectManager                        manager;
    SkeletalDismembermentComponent* const    pCut  = Util::makeBody( manager, tableID, Util::makeTwoLimbMeshWithLOD() );
    SkeletalMeshComponent* const             pUnit = pCut->getOwner().getComponent<SkeletalMeshComponent>();
    GameInstanceSubsystem::getSubsystem<AssetManager>().getLoadJobGroup().finishPendingAssetJobs();
    SW_REQUIRE_TRUE( pCut->severRegion( hashed_string( "Hand" ), float3{} ) );
    Util::finishFrames( manager, 2 );
    const shared_ptr<Mesh> severed = pUnit->getMesh();

    const shared_ptr<Mesh> dressed = Util::makeTwoLimbMeshWithLOD();
    {
        const test::HeldWorkers held;
        pUnit->setSkinSourceMesh( dressed );
        SW_EXPECT_TRUE( pUnit->getMesh() == dressed );
        manager.getPrimitiveRegistry().updateAssetWaiters( GameSeconds{ 1.0f / 60.0f } );
        SW_EXPECT_TRUE( pUnit->getFadeAlpha() <= 0.0f );
    }
    Util::finishFrames( manager, 2 );
    SW_EXPECT_TRUE( Util::isSameMesh( *severed, *pUnit->getMesh() ) );
    manager.getPrimitiveRegistry().updateAssetWaiters( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pUnit->getFadeAlpha() > 0.0f );
    SW_EXPECT_EQUAL( size_t{ 1 }, pCut->getPieces().size() ); // 조각을 다시 띄우지 않는다

    SW_EXPECT_TRUE( pCut->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_TRUE( pUnit->getMesh() == dressed );
    manager.endPlay();
}

/** @brief [SkeletalDismembermentTest] 결함: 자른 뒤 외형이 몸 메시를 다시 조립하면(옷 갈아입기) 잘린 팔이 되살아나고, 풀 반환이 옛 외형의 메시를 걸었다 — 새 메시에서도 잘려 있고, 되돌리면 새 메시다 */
SW_TEST_CASE( SkeletalDismembermentTest, NewBodyMeshStaysSevered )
{
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 자른 호출에서 메시가 걸린다
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다(피는 이 테스트의 일이 아니다)
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.fit.xml" ), R"(<FitTables><Region name="Hand" bones="hand" minWeight="0.5"/></FitTables>)" ).has_value() );
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "spine" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "hand" ), 0, BoneTransform{} );

    GameObjectManager               manager;
    GameObject*                     pBody          = manager.createGameObject( hashed_string( "Body" ) );
    SkeletalMeshComponent*          pUnit          = pBody->addComponent<SkeletalMeshComponent>();
    SkeletalDismembermentComponent* pDismemberment = pBody->addComponent<SkeletalDismembermentComponent>();
    SkeletalDismembermentTestUtil::fillSeveredChannel( *pDismemberment );
    pDismemberment->setRegionTablePath( test::ScopedScratchDomain::makeID( "body.fit.xml" ).str() );
    manager.beginPlay();
    pUnit->setSkeleton( skeleton );
    pUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBodyMesh() );
    const uint32 wholeCount = pUnit->getMesh()->getIndexCount();
    SW_REQUIRE_TRUE( pDismemberment->severRegion( hashed_string( "Hand" ), float3{} ) );
    const uint32 severedCount = pUnit->getMesh()->getIndexCount();
    SW_REQUIRE_TRUE( severedCount != wholeCount );

    const shared_ptr<Mesh> dressed = SkeletalDismembermentTestUtil::makeBodyMesh();
    pUnit->setSkinSourceMesh( dressed ); // 옷을 갈아입어 몸을 다시 조립했다
    SW_EXPECT_TRUE( pUnit->getMesh() != dressed );
    SW_EXPECT_EQUAL( severedCount, pUnit->getMesh()->getIndexCount() );
    SW_EXPECT_EQUAL( size_t{ 1 }, pDismemberment->getPieces().size() ); // 조각을 다시 띄우지 않는다

    SW_EXPECT_TRUE( pDismemberment->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_TRUE( pUnit->getMesh() == dressed ); // 옛 외형이 아니다
    manager.endPlay();
}

/**
 * @brief [SkeletalDismembermentTest] 결함: 자른 뒤 메시 id 를 바꿔 캐시에 있던 메시가 바로 걸리면(로드 단계 없음) 메시 사건이 오지 않아 잘린 팔이 되살아났다 — 새 메시에서도 잘려 있고, 되돌리면 새 메시다
 * @details 되돌리기는 잘린 영역을 먼저 비운다. 비우기 전에 온전한 메시를 걸면 그 자리의 메시 사건이 다시 잘라 되돌린 몸이 잘린 채로 남는다.
 */
SW_TEST_CASE( SkeletalDismembermentTest, MeshIDChangeStaysSevered )
{
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 자른 호출에서 메시가 걸린다
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다(피는 이 테스트의 일이 아니다)
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.fit.xml" ), R"(<FitTables><Region name="Hand" bones="hand" minWeight="0.5"/></FitTables>)" ).has_value() );
    const string           meshID = SkeletalDismembermentTestUtil::writeMesh( domain, "dressedbody.mesh", *SkeletalDismembermentTestUtil::makeBodyMesh() );
    const shared_ptr<Mesh> cached = MeshCache::load( meshID, MeshCPUAccess::Keep ); // 쥐고 있어 `setMeshID` 가 캐시 적중으로 바로 건다
    SW_REQUIRE_NOT_NULL( cached.get() );
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "spine" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "hand" ), 0, BoneTransform{} );

    GameObjectManager               manager;
    GameObject*                     pBody          = manager.createGameObject( hashed_string( "Body" ) );
    SkeletalMeshComponent*          pUnit          = pBody->addComponent<SkeletalMeshComponent>();
    SkeletalDismembermentComponent* pDismemberment = pBody->addComponent<SkeletalDismembermentComponent>();
    SkeletalDismembermentTestUtil::fillSeveredChannel( *pDismemberment );
    pDismemberment->setRegionTablePath( test::ScopedScratchDomain::makeID( "body.fit.xml" ).str() );
    manager.beginPlay();
    pUnit->setSkeleton( skeleton );
    pUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBodyMesh() );
    SW_REQUIRE_TRUE( pDismemberment->severRegion( hashed_string( "Hand" ), float3{} ) );
    const uint32 severedCount = pUnit->getMesh()->getIndexCount();

    pUnit->setMeshID( meshID );
    SW_EXPECT_TRUE( pUnit->getMesh() != cached );
    SW_EXPECT_EQUAL( severedCount, pUnit->getMesh()->getIndexCount() );
    SW_EXPECT_EQUAL( size_t{ 1 }, pDismemberment->getPieces().size() ); // 조각을 다시 띄우지 않는다

    SW_EXPECT_TRUE( pDismemberment->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_TRUE( pUnit->getMesh() == cached );
    manager.endPlay();
}

/** @brief [SkeletalDismembermentTest] 잘린 영역은 오브젝트 상태에 실리고, 다시 지은 몸은 메시가 서는 대로 잘려 있다. 조각은 오브젝트 상태가 아니라 컴포넌트 상태(코덱)에 실려 여기서는 없다 */
SW_TEST_CASE( SkeletalDismembermentTest, RestoredBodyIsSeveredAgain )
{
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 자른 호출에서 메시가 걸린다
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다(피는 이 테스트의 일이 아니다)
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.fit.xml" ), R"(<FitTables><Region name="Hand" bones="hand" minWeight="0.5"/></FitTables>)" ).has_value() );
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "spine" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "hand" ), 0, BoneTransform{} );

    GameObjectManager               manager;
    GameObject*                     pBody          = manager.createGameObject( hashed_string( "Body" ) );
    SkeletalMeshComponent*          pUnit          = pBody->addComponent<SkeletalMeshComponent>();
    SkeletalDismembermentComponent* pDismemberment = pBody->addComponent<SkeletalDismembermentComponent>();
    SkeletalDismembermentTestUtil::fillSeveredChannel( *pDismemberment );
    pDismemberment->setRegionTablePath( test::ScopedScratchDomain::makeID( "body.fit.xml" ).str() );
    manager.beginPlay();
    pUnit->setSkeleton( skeleton );
    pUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBodyMesh() );
    SW_REQUIRE_TRUE( pDismemberment->severRegion( hashed_string( "Hand" ), float3{} ) );
    const uint32 severedCount = pUnit->getMesh()->getIndexCount();
    SW_REQUIRE_EQUAL( size_t{ 1 }, pDismemberment->getPieces().size() );
    SW_EXPECT_TRUE( manager.resolveGameObject( pDismemberment->getPieces()[0]._object )->isTransient() );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pBody, bytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) );

    GameObject*       pRestored = manager.createGameObject( hashed_string( "Restored" ) );
    ObjectLoadContext context{ SerializePurpose::Snapshot };
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, bytes.data(), bytes.size(), context ) != 0 );
    SkeletalMeshComponent*                pRestoredUnit = pRestored->getComponent<SkeletalMeshComponent>();
    const SkeletalDismembermentComponent* pRestoredCut  = pRestored->getComponent<SkeletalDismembermentComponent>();
    SW_REQUIRE_TRUE( pRestoredUnit != nullptr && pRestoredCut != nullptr );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 시작한다(표를 읽는다) — 몸 메시는 아직 없다
    pRestoredUnit->setSkeleton( skeleton );
    pRestoredUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBodyMesh() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( severedCount, pRestoredUnit->getMesh()->getIndexCount() );
    SW_EXPECT_EQUAL( size_t{ 1 }, pRestoredCut->getSeveredRegions().size() );
    SW_EXPECT_TRUE( pRestoredCut->getPieces().empty() );
    manager.endPlay();
}

/**
 * @brief [SkeletalDismembermentTest] 결함: 날아가는 조각(파생 오브젝트)이 있는 리플레이 키는 조각 바디에 짝이 없어 물리 상태를 거절했다(`PhysicsScene.SimulationStateUserDataUnmapped`).
 *        키를 되돌리면 조각이 새 id 로 다시 서서 (몸, 차례)로 짝지어지고, 그 뒤 300 스텝의 조각 자리가 키를 찍은 뒤의 300 스텝과 비트까지 같다.
 */
SW_TEST_CASE( SkeletalDismembermentTest, SeveredPieceKeyReplaysExactly )
{
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다(피는 이 테스트의 일이 아니다)
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 리플레이처럼 자른 호출에서 끝난다
    constexpr uint32                kStepCount = 300;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.fit.xml" ), R"(<FitTables><Region name="Hand" bones="hand" minWeight="0.5"/></FitTables>)" ).has_value() );
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "spine" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "hand" ), 0, BoneTransform{} );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/dismemberment.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/dismemberment.scene" );
    GameObjectManager& manager = *pScene->getObjectManager();

    RigidBodyComponent* pFloor = manager.createGameObject( hashed_string( "Floor" ) )->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pFloor );
    PhysicsShapeDesc3D floorShape;
    floorShape._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    pFloor->setShape( floorShape );
    pFloor->setBodyType( PhysicsBodyType::Static );
    pFloor->setLocalPosition( float3{ 0.0f, -0.5f, 0.0f } );
    GameObject*                     pBody          = manager.createGameObject( hashed_string( "Body" ) );
    SkeletalMeshComponent*          pUnit          = pBody->addComponent<SkeletalMeshComponent>();
    SkeletalDismembermentComponent* pDismemberment = pBody->addComponent<SkeletalDismembermentComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pDismemberment != nullptr );
    SkeletalDismembermentTestUtil::fillSeveredChannel( *pDismemberment );
    pDismemberment->setRegionTablePath( test::ScopedScratchDomain::makeID( "body.fit.xml" ).str() );
    pUnit->setLocalPosition( float3{ 0.0f, 2.0f, 0.0f } );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    pUnit->setSkeleton( skeleton );
    pUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBoxHandMesh() );
    manager.update( GameSeconds{ kStep } );
    SW_REQUIRE_TRUE( pDismemberment->severRegion( hashed_string( "Hand" ), float3{ 1.0f, 2.0f, 0.5f } ) );
    for ( uint32 step = 0; step < 10; ++step )
    {
        manager.update( GameSeconds{ kStep } ); // 키는 조각이 날아가는 중에 찍는다
    }

    MemoryLocalStoreBackend  database;
    DismembermentKeyTestGame instance{ database };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pDismemberment->getPieces().size() );
    const GameObjectHandle capturedPiece = pDismemberment->getPieces()[0]._object;
    vector<float3>         listRecorded;
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        listRecorded.push_back( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( capturedPiece ) ) );
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                     pRestoredBody = manager.findGameObjectByName( hashed_string( "Body" ) );
    const SkeletalDismembermentComponent* const pRestoredCut  = pRestoredBody != nullptr ? pRestoredBody->getComponent<SkeletalDismembermentComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredCut );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pRestoredCut->getPieces().size() );
    const GameObjectHandle restoredPiece = pRestoredCut->getPieces()[0]._object;
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( restoredPiece ) );
    SW_EXPECT_TRUE( restoredPiece.objectID() != capturedPiece.objectID() ); // 새 id 로 섰다. 짝은 (몸, 차례)가 맺는다
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        SW_EXPECT_TRUE( test::ReplayBodyTestUtil::isSame( test::ReplayBodyTestUtil::readPosition( manager.resolveGameObject( restoredPiece ) ), listRecorded[step] ) );
    }
    // 되돌린 조각은 몸 메시가 설 때까지 숨어 있다가 그 영역의 메시를 받는다. 메시가 비었는지로 가르면 머티리얼과 함께 걸린 기본 도형(큐브)을 메시로 보아 영영 큐브로 남았다.
    SW_EXPECT_FALSE( SkeletalDismembermentTestUtil::findPieceDraw( manager, pRestoredCut->getPieces()[0] )->isVisible() );
    SkeletalMeshComponent* const pRestoredUnit = pRestoredBody->getComponent<SkeletalMeshComponent>();
    pRestoredUnit->setSkeleton( skeleton );
    pRestoredUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBoxHandMesh() );
    const MeshComponent* const pRestoredDraw = SkeletalDismembermentTestUtil::findPieceDraw( manager, pRestoredCut->getPieces()[0] );
    SW_EXPECT_TRUE( pRestoredDraw->isVisible() );
    SW_EXPECT_EQUAL( 36u, pRestoredDraw->getMesh()->getVertexCount() );
    manager.endPlay();
}

/** @brief [SkeletalDismembermentTest] 감염체의 다리가 부서지면 그 영역이 떨어지고, 연령 설정(`gv_gore`)을 끄면 몸은 온전한 채 기어 오기만 한다 */
SW_TEST_CASE( SkeletalDismembermentTest, ThreatLegBreakSeversUnlessGoreIsOff )
{
    SW_EXPECT_LOG( "SkeletalDismemberment.AppearanceSurfaceMissing" ); // 외형 없는 몸이다
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 자른 호출에서 끝난다
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.fit.xml" ), R"(<FitTables><Region name="Hand" bones="hand" minWeight="0.5"/></FitTables>)" ).has_value() );
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "spine" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "hand" ), 0, BoneTransform{} );

    GameObjectManager manager;
    const auto        makeBody = [&manager, &skeleton]( const utf8* pName ) -> GameObject*
    {
        GameObject*                     pObject = manager.createGameObject( hashed_string( pName ) );
        SkeletalMeshComponent*          pUnit   = pObject->addComponent<SkeletalMeshComponent>();
        SkeletalDismembermentComponent* pCut    = pObject->addComponent<SkeletalDismembermentComponent>();
        InfectedComponent*                pThreat = pObject->addComponent<InfectedComponent>();
        SkeletalDismembermentTestUtil::fillSeveredChannel( *pCut );
        pCut->setRegionTablePath( test::ScopedScratchDomain::makeID( "body.fit.xml" ).str() );
        test::ReflectedFieldRead::write( *pThreat, "_legHealth", 10.0f );
        test::ReflectedFieldRead::write( *pThreat, "_legRegion", hashed_string( "Hand" ) );
        pUnit->setSkeleton( skeleton );
        pUnit->setSkinSourceMesh( SkeletalDismembermentTestUtil::makeBodyMesh() );
        return pObject;
    };
    GameObject* pShown  = makeBody( "Shown" );
    GameObject* pHidden = makeBody( "Hidden" );
    manager.beginPlay();

    pShown->getComponent<InfectedComponent>()->damage( manager, 0.0f, 10.0f );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( ( pShown->getComponent<SkeletalDismembermentComponent>() )->getSeveredRegions().size() ) );

    GlobalVariableManager* pVariables = GameInstanceSubsystem::findSubsystem<GlobalVariableManager>();
    SW_REQUIRE_NOT_NULL( pVariables );
    GlobalVariableInfo* pGore = pVariables->findVariable( "gv_gore" );
    SW_REQUIRE_NOT_NULL( pGore );
    {
        const test::ScopedGlobalVariableValue gore{ *pGore, "false" };
        SW_REQUIRE_TRUE( gore.isApplied() );
        pHidden->getComponent<InfectedComponent>()->damage( manager, 0.0f, 10.0f );
    }
    SW_EXPECT_TRUE( InfectedComponentTestAccess::isCrawling( *pHidden->getComponent<InfectedComponent>() ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( ( pHidden->getComponent<SkeletalDismembermentComponent>() )->getSeveredRegions().size() ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
