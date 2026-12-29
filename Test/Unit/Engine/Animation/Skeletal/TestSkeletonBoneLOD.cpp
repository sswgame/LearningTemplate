#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Skeletal/SkeletonTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSkeletonBoneLOD )

using namespace sw;

namespace
{
    /** @struct SkeletonBoneLODTestAccess @brief `SkeletonBoneLOD` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkeletonBoneLODTestAccess
    {
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";
        static constexpr const utf8* kListCoreBoneField = "_listCoreBone";

        static bool loadFromDetachedText( SkeletonBoneLOD& self, string_view xml, string_view sourceLabel, DataInheritanceSource& source )
        {
            return test::ReflectedMethod<bool( string_view, string_view, DataInheritanceSource& )>::call( self, kLoadFromDetachedText, xml, sourceLabel, source );
        }

        static bool loadFromDetachedText( SkeletonBoneLOD& self, string_view xml, string_view sourceLabel )
        {
            DataInheritanceAssetSource source;
            return test::ReflectedMethod<bool( string_view, string_view, DataInheritanceSource& )>::call( self, kLoadFromDetachedText, xml, sourceLabel, source );
        }
        static const vector<hashed_string>& getCoreBones( const SkeletonBoneLOD& self ) { return test::ReflectedFieldRead::readReference<vector<hashed_string>>( self, kListCoreBoneField ); }
    };
} // namespace

// 본 LOD — 메시 LOD 에서 지은 마스크(가중치 없는 본 빼기), 핵심 본과 부모 사슬 보존, 손 파일의 핵심 본 제거 오류, 부모 파일 상속, 스켈레톤 경로와의 왕복. 디바이스 없음(nogpu).

namespace
{
    struct SkeletonBoneLODTestUtil
    {
        enum Bone : uint32
        {
            kRoot = 0,
            kSpine,
            kHead,
            kHand,
            kFinger,
            kKneeIK,
            kBoneCount
        };

        static constexpr const utf8* kBoneLODMasksField = "_boneLODMasks"; ///< `SkeletalMeshComponent` 의 본 LOD(`BoneLODMasks`)
        static constexpr const utf8* kMaskSetField      = "_maskSet";      ///< `BoneLODMasks` 가 쥔 마스크 한 벌

        /** @brief root → spine → (head, hand → finger), root → kneeIK(가중치 없는 IK 대상) 입니다. */
        static Skeleton makeSkeleton()
        {
            Skeleton skeleton;
            (void)skeleton.addBone( hashed_string( "root" ), -1, BoneTransform{} );
            (void)skeleton.addBone( hashed_string( "spine" ), static_cast<int32>( kRoot ), BoneTransform{} );
            (void)skeleton.addBone( hashed_string( "head" ), static_cast<int32>( kSpine ), BoneTransform{} );
            (void)skeleton.addBone( hashed_string( "hand" ), static_cast<int32>( kSpine ), BoneTransform{} );
            (void)skeleton.addBone( hashed_string( "finger" ), static_cast<int32>( kHand ), BoneTransform{} );
            (void)skeleton.addBone( hashed_string( "kneeIK" ), static_cast<int32>( kRoot ), BoneTransform{} );
            return skeleton;
        }

        static MeshSkinVertex makeSkin( uint16 joint )
        {
            MeshSkinVertex skin{};
            skin._arrJoint[0]  = joint;
            skin._arrWeight[0] = 1.0f;
            return skin;
        }

        /** @brief LOD 0 은 spine · head · hand · finger 를, LOD 1 은 손가락 없이 spine · head · hand 만 가중치로 쓰는 스킨드 메시입니다. */
        static shared_ptr<Mesh> makeMesh()
        {
            vector<MeshVertex> listVertex( 6u );
            for ( size_t index = 0; index < listVertex.size(); ++index )
            {
                listVertex[index]._arrPosition[0] = static_cast<float>( index % 3u );
                const size_t triangle             = index / 3u;
                listVertex[index]._arrPosition[1] = static_cast<float>( triangle );
                listVertex[index]._arrNormal[2]   = 1.0f;
            }
            vector<uint32>   listIndex{ 0, 1, 2, 3, 4, 5 };
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( mesh->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ) );
            SW_EXPECT_TRUE( mesh->setSkin( { makeSkin( kSpine ), makeSkin( kHead ), makeSkin( kHand ), makeSkin( kFinger ), makeSkin( kFinger ), makeSkin( kFinger ) }, MeshSkinBinding::makeIdentity( kBoneCount ) ) );
            MeshLODLevel level{};
            level._listVertex.resize( 3u );
            level._listIndex      = { 0, 1, 2 };
            level._error          = 0.01f;
            level._listSkinVertex = { makeSkin( kSpine ), makeSkin( kHead ), makeSkin( kHand ) };
            SW_EXPECT_TRUE( mesh->setLODs( { level } ) );
            return mesh;
        }
    };
} // namespace

/**
 * @brief [SkeletonBoneLODTest] 메시 LOD 1 이 가중치로 쓰지 않는 본(손가락 · IK 대상)이 빠지고, 쓰는 본과 그 부모 사슬(root)은 남는지 검증
 */
SW_TEST_CASE( SkeletonBoneLODTest, MeshMasksDropBonesTheLevelDoesNotWeight )
{
    using Util                      = SkeletonBoneLODTestUtil;
    const Skeleton         skeleton = Util::makeSkeleton();
    const shared_ptr<Mesh> mesh     = Util::makeMesh();
    vector<uint8>          requiredMask;
    SW_REQUIRE_TRUE( SkeletonBoneLOD::tryComputeRequiredMask( skeleton, nullptr, {}, requiredMask, "test" ) );
    vector<vector<uint8>> listMask;
    SkeletonBoneLOD::computeMeshMasks( skeleton, *mesh, requiredMask, listMask );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listMask.size() ) );
    const vector<uint8>& mask = listMask[0];
    SW_EXPECT_TRUE( mask[Util::kRoot] == SW_TRUE ); // 쓰는 본의 부모 사슬
    SW_EXPECT_TRUE( mask[Util::kSpine] == SW_TRUE );
    SW_EXPECT_TRUE( mask[Util::kHead] == SW_TRUE );
    SW_EXPECT_TRUE( mask[Util::kHand] == SW_TRUE );
    SW_EXPECT_TRUE( mask[Util::kFinger] == SW_FALSE );
    SW_EXPECT_TRUE( mask[Util::kKneeIK] == SW_FALSE );

    // 단계를 다시 걸면 관절 목록도 새 단계 것이다. 가중치 0 인 관절(kneeIK)은 들지 않는다.
    MeshLODLevel level{};
    level._listVertex.resize( 3u );
    level._listIndex                    = { 0, 1, 2 };
    level._error                        = 0.01f;
    level._listSkinVertex               = { Util::makeSkin( Util::kFinger ), Util::makeSkin( Util::kFinger ), Util::makeSkin( Util::kFinger ) };
    level._listSkinVertex[0]._arrJoint[1] = static_cast<uint16>( Util::kKneeIK );
    SW_REQUIRE_TRUE( mesh->setLODs( { level } ) );
    SkeletonBoneLOD::computeMeshMasks( skeleton, *mesh, requiredMask, listMask );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listMask.size() ) );
    SW_EXPECT_TRUE( listMask[0][Util::kFinger] == SW_TRUE );
    SW_EXPECT_TRUE( listMask[0][Util::kHead] == SW_FALSE );
    SW_EXPECT_TRUE( listMask[0][Util::kKneeIK] == SW_FALSE );
}

/**
 * @brief [SkeletonBoneLODTest] 선언한 핵심 본(kneeIK) · 사용처의 본(finger) · 스켈레톤 소켓의 부모 본과 그 부모 사슬이 메시 마스크에서도 빠지지 않는지 검증
 */
SW_TEST_CASE( SkeletonBoneLODTest, CoreBonesSocketsAndTheirParentsAreKept )
{
    using Util          = SkeletonBoneLODTestUtil;
    const Skeleton base = Util::makeSkeleton();
    // 소켓은 스켈레톤 데이터에서 바로 나온다 — 변형이 더한 소켓의 부모 본도 지킨다.
    SkeletonVariant variant{};
    variant._base = "base.skeleton.xml";
    SkeletonSocket socket{};
    socket._name       = hashed_string( "Muzzle" );
    socket._parentBone = hashed_string( "finger" );
    variant._listSocket.push_back( socket );
    Skeleton skeleton;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( skeleton, variant, base, "test" ) );

    SkeletonBoneLOD boneLOD;
    SW_REQUIRE_TRUE( SkeletonBoneLODTestAccess::loadFromDetachedText( boneLOD, R"(<SkeletonBoneLOD><coreBones><bone name="kneeIK"/></coreBones></SkeletonBoneLOD>)", "test" ) );
    SW_EXPECT_EQUAL( 0u, boneLOD.getLevelCount() ); // 단계가 없으면 메시 LOD 에서 짓는다
    vector<uint8> requiredMask;
    SW_REQUIRE_TRUE( SkeletonBoneLOD::tryComputeRequiredMask( skeleton, &boneLOD, {}, requiredMask, "test" ) );
    SW_EXPECT_TRUE( requiredMask[Util::kKneeIK] == SW_TRUE );
    SW_EXPECT_TRUE( requiredMask[Util::kFinger] == SW_TRUE ); // 소켓 부모
    SW_EXPECT_TRUE( requiredMask[Util::kHand] == SW_TRUE );   // 그 부모 사슬
    SW_EXPECT_TRUE( requiredMask[Util::kHead] == SW_FALSE );

    vector<vector<uint8>> listMask;
    SkeletonBoneLOD::computeMeshMasks( skeleton, *Util::makeMesh(), requiredMask, listMask );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listMask.size() ) );
    SW_EXPECT_TRUE( listMask[0][Util::kFinger] == SW_TRUE );
    SW_EXPECT_TRUE( listMask[0][Util::kKneeIK] == SW_TRUE );

    // 사용처가 알린 본(`SkeletalMeshComponent::requireBones` — 리그 · 래그돌 · 알림)도 같은 길이다.
    SW_REQUIRE_TRUE( SkeletonBoneLOD::tryComputeRequiredMask( base, nullptr, { hashed_string( "finger" ), hashed_string( "notInSkeleton" ) }, requiredMask, "test" ) );
    SW_EXPECT_TRUE( requiredMask[Util::kFinger] == SW_TRUE );
    SW_EXPECT_TRUE( requiredMask[Util::kSpine] == SW_TRUE );
}

/**
 * @brief [SkeletonBoneLODTest] 손 파일이 같은 파일의 핵심 본을 빼면 읽기 오류이고, 사용처의 핵심 본의 부모를 빼면(자손으로 빠짐) 마스크 짓기 오류로 마스크가 없는지 검증
 */
SW_TEST_CASE( SkeletonBoneLODTest, HandWrittenLevelsMustNotRemoveCoreBones )
{
    using Util              = SkeletonBoneLODTestUtil;
    const Skeleton skeleton = Util::makeSkeleton();
    {
        SW_EXPECT_LOG( "SkeletonBoneLOD.CoreBoneRemoved" );
        SkeletonBoneLOD boneLOD;
        SW_EXPECT_FALSE( SkeletonBoneLODTestAccess::loadFromDetachedText( boneLOD,
                                                                          R"(<SkeletonBoneLOD><coreBones><bone name="kneeIK"/></coreBones><levels><level max_screen_size="0.2"><remove><item>kneeIK</item></remove></level></levels></SkeletonBoneLOD>)", "test" ) );
        SW_EXPECT_EQUAL( 0u, boneLOD.getLevelCount() );
    }
    SkeletonBoneLOD boneLOD;
    SW_REQUIRE_TRUE( SkeletonBoneLODTestAccess::loadFromDetachedText( boneLOD, R"(<SkeletonBoneLOD><levels><level max_screen_size="0.2"><remove><item>hand</item></remove></level></levels></SkeletonBoneLOD>)", "test" ) );
    vector<uint8>         requiredMask;
    vector<vector<uint8>> listMask;
    // 핵심 본이 없으면 손 표 그대로다.
    SW_REQUIRE_TRUE( SkeletonBoneLOD::tryComputeRequiredMask( skeleton, &boneLOD, {}, requiredMask, "test" ) );
    SW_REQUIRE_TRUE( boneLOD.tryComputeMasks( skeleton, requiredMask, listMask, "test" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listMask.size() ) );
    SW_EXPECT_TRUE( listMask[0][Util::kFinger] == SW_FALSE );
    // 사용처가 손가락을 쓰면(소켓) 손을 빼는 표는 오류다 — 조용히 손가락을 굳히지 않는다.
    SW_EXPECT_LOG( "SkeletonBoneLOD.CoreBoneRemoved" );
    SW_REQUIRE_TRUE( SkeletonBoneLOD::tryComputeRequiredMask( skeleton, &boneLOD, { hashed_string( "finger" ) }, requiredMask, "test" ) );
    SW_EXPECT_FALSE( boneLOD.tryComputeMasks( skeleton, requiredMask, listMask, "test" ) );
    SW_EXPECT_TRUE( listMask.empty() );
}

/**
 * @brief [SkeletonBoneLODTest] 입력(스켈레톤 · 메시 · 사용처 본)이 같으면 마스크 한 벌을 함께 쓰고, 하나라도 다르면 다른 벌인지 검증
 */
SW_TEST_CASE( SkeletonBoneLODTest, MaskSetIsSharedOnlyForTheSameInputs )
{
    using Util                             = SkeletonBoneLODTestUtil;
    const Skeleton              skeleton   = Util::makeSkeleton();
    const shared_ptr<Mesh>      mesh       = Util::makeMesh();
    const shared_ptr<Mesh>      otherMesh  = Util::makeMesh();
    const vector<hashed_string> listNoBone = {};
    const vector<hashed_string> listFinger = { hashed_string( "finger" ) };

    SkeletonBoneLODMaskCache                       cache;
    const shared_ptr<const SkeletonBoneLODMaskSet> first  = cache.getOrCreate( skeleton, nullptr, mesh.get(), listNoBone, "test" );
    const shared_ptr<const SkeletonBoneLODMaskSet> second = cache.getOrCreate( skeleton, nullptr, mesh.get(), listNoBone, "test" );
    SW_REQUIRE_TRUE( first != nullptr );
    SW_EXPECT_TRUE( first.get() == second.get() );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( first->_listMask.size() ) );
    SW_EXPECT_TRUE( first->_listMask[0][Util::kFinger] == SW_FALSE );

    const shared_ptr<const SkeletonBoneLODMaskSet> withFinger = cache.getOrCreate( skeleton, nullptr, mesh.get(), listFinger, "test" );
    SW_REQUIRE_TRUE( withFinger != nullptr );
    SW_EXPECT_TRUE( withFinger.get() != first.get() );
    SW_EXPECT_TRUE( withFinger->_listMask[0][Util::kFinger] == SW_TRUE );
    SW_EXPECT_TRUE( cache.getOrCreate( skeleton, nullptr, otherMesh.get(), listNoBone, "test" ).get() != first.get() );
    const Skeleton otherSkeleton = Util::makeSkeleton();
    SW_EXPECT_TRUE( cache.getOrCreate( otherSkeleton, nullptr, mesh.get(), listNoBone, "test" ).get() != first.get() );
}

/**
 * @brief [SkeletonBoneLODTest] 변형의 본 LOD 파일이 `_base` 로 부모의 핵심 본을 물려받고, 더하기와 `_op="Remove"` 빼기만 적는지 검증
 */
SW_TEST_CASE( SkeletonBoneLODTest, VariantInheritsParentCoreBones )
{
    test::MapDataInheritanceSource source;
    source.add( "a/base.bonelod.xml", R"(<SkeletonBoneLOD><coreBones><bone name="kneeIK"/><bone name="head"/></coreBones></SkeletonBoneLOD>)" );
    SkeletonBoneLOD boneLOD;
    SW_REQUIRE_TRUE( SkeletonBoneLODTestAccess::loadFromDetachedText( boneLOD, R"(<SkeletonBoneLOD _base="a/base.bonelod.xml"><coreBones><bone name="cape"/><bone name="head" _op="Remove"/></coreBones></SkeletonBoneLOD>)",
                                                                      "a/variant.bonelod.xml", source ) );
    const vector<hashed_string>& listCore = SkeletonBoneLODTestAccess::getCoreBones( boneLOD );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listCore.size() ) );
    SW_EXPECT_TRUE( listCore[0] == hashed_string( "kneeIK" ) );
    SW_EXPECT_TRUE( listCore[1] == hashed_string( "cape" ) );

    // 변형이 뒤에 붙인 본(망토)은 부모 파일 이름으로 지켜진다 — 이름으로 찾으므로 부모 본 번호와 무관하다.
    const Skeleton  base = SkeletonBoneLODTestUtil::makeSkeleton();
    SkeletonVariant variant{};
    variant._base = "base.skeleton.xml";
    SkeletonAddedBone cape{};
    cape._name       = hashed_string( "cape" );
    cape._parentBone = hashed_string( "spine" );
    variant._listAddedBone.push_back( cape );
    Skeleton skeleton;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( skeleton, variant, base, "test" ) );
    vector<uint8> requiredMask;
    SW_REQUIRE_TRUE( SkeletonBoneLOD::tryComputeRequiredMask( skeleton, &boneLOD, {}, requiredMask, "test" ) );
    const optional<uint32> capeBone = skeleton.findBoneIndex( hashed_string( "cape" ) );
    SW_REQUIRE_TRUE( capeBone.has_value() );
    SW_EXPECT_TRUE( requiredMask[*capeBone] == SW_TRUE );
    SW_EXPECT_TRUE( requiredMask[SkeletonBoneLODTestUtil::kHead] == SW_FALSE );
}

/** @brief [SkeletonBoneLODTest] 결함: 메시 공간 정점이 작고 본 배율로 키우는 모델(FBX 아마추어)은 컬링 반지름이 정점 경계뿐이라 작은 인스턴스 컬링이 말 그림자를 뺐다 — 레퍼런스 포즈의 본 자리까지 덮는다 */
SW_TEST_CASE( SkeletonBoneLODTest, SkinnedBoundsCoverTheReferenceBones )
{
    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
    BoneTransform farPose{};
    farPose._translation = float3{ 0.0f, 100.0f, 0.0f };
    (void)skeleton->addBone( hashed_string( "head" ), 0, farPose );

    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SkeletalMeshComponent* pUnit   = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr );
    pUnit->setSkinSourceMesh( SkeletonBoneLODTestUtil::makeMesh() ); // 정점은 원점에서 몇 m 안이다
    pUnit->setSkeleton( skeleton );
    SW_EXPECT_TRUE( pUnit->getBoundsRadius() >= 97.0f * MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._skinnedBoundsScale );
}

/**
 * @brief [SkeletonBoneLODTest] 결함: 사용처가 같은 본을 다시 내면(외형 조립은 조립마다 소켓 본 구독을 새로 낸다) 마스크를 버리고 다시 지었다 — 모은 본이 같으면 쥔 벌을 그대로 쓰고, 다르면 다시 짓는다
 * @details load/appearance_churn 200 명에서 교체 프레임마다 `Task.Animation.boneLODMasks` 가 200 번 돌았다. 옛 코드는 쥔 벌을 먼저 놓아(이 유닛이 유일한 주인) 약한 참조가 끊긴다.
 */
SW_TEST_CASE( SkeletonBoneLODTest, SameBonesRequiredAgainKeepTheMaskSet )
{
    using Util = SkeletonBoneLODTestUtil;
    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SkeletalMeshComponent* pUnit   = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr );
    pUnit->setSkinSourceMesh( Util::makeMesh() );
    pUnit->setSkeleton( make_shared<Skeleton>( Util::makeSkeleton() ) );
    Subscription requirement = pUnit->requireBones( { hashed_string( "finger" ) } );
    (void)pUnit->beginAnimationFrame( 1.0f / 60.0f, 1, 1 );

    const shared_ptr<const SkeletonBoneLODMaskSet>& maskSet = test::ReflectedFieldRead::readReference<shared_ptr<const SkeletonBoneLODMaskSet>>( test::ReflectedFieldRead::readReference<BoneLODMasks>( *pUnit, Util::kBoneLODMasksField ), Util::kMaskSetField );
    SW_REQUIRE_TRUE( maskSet != nullptr );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( maskSet->_listMask.size() ) );
    SW_EXPECT_TRUE( maskSet->_listMask[0][Util::kFinger] == SW_TRUE );
    weak_ptr<const SkeletonBoneLODMaskSet> built;
    built = maskSet;

    requirement = pUnit->requireBones( { hashed_string( "finger" ) } ); // 새 구독을 받고 옛 구독을 놓는다 — 모은 본은 그대로다
    (void)pUnit->beginAnimationFrame( 1.0f / 60.0f, 2, 2 );
    SW_EXPECT_FALSE( built.expired() );
    SW_EXPECT_TRUE( built.lock().get() == maskSet.get() );

    requirement = pUnit->requireBones( { hashed_string( "kneeIK" ) } ); // 본이 바뀌면 다시 짓는다
    (void)pUnit->beginAnimationFrame( 1.0f / 60.0f, 3, 3 );
    SW_REQUIRE_TRUE( maskSet != nullptr );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( maskSet->_listMask.size() ) );
    SW_EXPECT_TRUE( maskSet->_listMask[0][Util::kKneeIK] == SW_TRUE );
    SW_EXPECT_TRUE( maskSet->_listMask[0][Util::kFinger] == SW_FALSE );
}

/**
 * @brief [SkeletonBoneLODTest] `makeSkeletonCandidatePaths` 는 `makePathForSkeleton` 의 역함수다 — 임포트 옆 폴더 안 · 같은 폴더 후보 둘 다 원래 본 LOD 경로로 돌아온다
 * @details 본 LOD 확장자가 아니면 후보를 내지 않는다(둘 다 빈 글).
 */
SW_TEST_CASE( SkeletonBoneLODTest, SkeletonCandidatesRoundTripToTheBoneLODPath )
{
    string importedPath;
    string siblingPath;
    SkeletonBoneLOD::makeSkeletonCandidatePaths( "a/knight.bonelod.xml", importedPath, siblingPath );
    SW_EXPECT_EQUAL( string( "a/knight/knight.skeleton.xml" ), importedPath ); // 임포트한 스켈레톤은 옆 폴더 안, 손 파일은 같은 폴더다
    SW_EXPECT_EQUAL( string( "a/knight.skeleton.xml" ), siblingPath );
    SW_EXPECT_EQUAL( string( "a/knight.bonelod.xml" ), SkeletonBoneLOD::makePathForSkeleton( importedPath ) );
    SW_EXPECT_EQUAL( string( "a/knight.bonelod.xml" ), SkeletonBoneLOD::makePathForSkeleton( siblingPath ) );
    SW_EXPECT_EQUAL( string( "scratch/a/knight.bonelod.xml" ), SkeletonBoneLOD::makePathForSkeleton( "scratch/a/knight/knight.skeleton.xml" ) ); // 작업 도메인 사본도 같다

    importedPath = "stale";
    siblingPath  = "stale";
    SkeletonBoneLOD::makeSkeletonCandidatePaths( "a/knight.skeleton.xml", importedPath, siblingPath );
    SW_EXPECT_TRUE( importedPath.empty() );
    SW_EXPECT_TRUE( siblingPath.empty() );
}

SW_TEST_FILE_END()
