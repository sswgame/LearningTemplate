#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Animation/Skeletal/SkeletonMirrorTable.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Skeletal/SkeletonTestAccess.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    /** @struct SkeletonVariantTestAccess @brief `SkeletonVariant` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkeletonVariantTestAccess
    {
        static string toXML( const SkeletonVariant& self )
        {
            return XMLSerializer::serialize( &self, *SkeletonVariant::StaticType() );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestSkeletonVariant )

using namespace sw;

// 스켈레톤 변형 — 부모와 합치기, 부모 본 번호 유지, 호환성 검사(메시 · 클립), 비율이 다른 변형에 클립을 재생하는 규칙. 디바이스 없음(nogpu).

namespace
{
    struct SkeletonVariantTestUtil
    {
        /** @brief 부모 사슬 bone0 → bone1 → bone2 입니다(본마다 Y 로 1 m). */
        static Skeleton makeBase() { return test::PlayableTestUtil::makeChainSkeleton( 3u ); }

        static SkeletonBoneOverride makeOverride( const utf8* pBone, float32 translationScale, RetargetTranslationMode mode )
        {
            SkeletonBoneOverride boneOverride{};
            boneOverride._bone             = hashed_string( pBone );
            boneOverride._translationScale = translationScale;
            boneOverride._translationMode  = mode;
            return boneOverride;
        }

        static SkeletonAddedBone makeAdded( const utf8* pName, const utf8* pParent )
        {
            SkeletonAddedBone added{};
            added._name                       = hashed_string( pName );
            added._parentBone                 = hashed_string( pParent );
            added._referencePose._translation = float3{ 0.0f, -0.5f, 0.0f };
            return added;
        }

        /** @brief @p skeleton 의 뼈대로 1 초짜리 원본 클립을 raw 코덱으로 압축합니다. */
        static void makeClip( const Skeleton& skeleton, AnimationClip& outClip )
        {
            const IAnimationCodec* pCodec = IAnimationCodec::getEntries().findByName( "raw" );
            SW_REQUIRE_TRUE( pCodec != nullptr );
            SW_REQUIRE_TRUE( outClip.compressFrom( test::PlayableTestUtil::makeChainRawClip( skeleton, 31u, 30.0f, 0.5f ), *pCodec, AnimationCodecSettings{}, nullptr ) );
        }
    };
} // namespace

/**
 * @brief [SkeletonVariantTest] 더한 본이 뒤에 붙어 부모 번호 · 부모 인덱스가 그대로이고, 앞쪽 본 배치 지문도 그대로인지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, AddedBonesKeepBaseNumbersAndLayout )
{
    using Util          = SkeletonVariantTestUtil;
    const Skeleton base = Util::makeBase();

    SkeletonVariant variant{};
    variant._base = "base.skeleton.xml";
    variant._listAddedBone.push_back( Util::makeAdded( "hair0", "bone2" ) );
    variant._listAddedBone.push_back( Util::makeAdded( "hair1", "hair0" ) ); // 앞서 더한 본도 부모가 된다

    Skeleton merged;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( merged, variant, base, "test" ) );
    SW_REQUIRE_EQUAL( 5u, merged.getBoneCount() );
    for ( uint32 boneIndex = 0; boneIndex < base.getBoneCount(); ++boneIndex )
    {
        SW_EXPECT_TRUE( merged.getBone( boneIndex )._name == base.getBone( boneIndex )._name );
        SW_EXPECT_EQUAL( base.getBone( boneIndex )._parentIndex, merged.getBone( boneIndex )._parentIndex );
        SW_EXPECT_FALSE( merged.isAddedBone( boneIndex ) );
    }
    SW_EXPECT_EQUAL( 2, merged.getBone( 3u )._parentIndex );
    SW_EXPECT_EQUAL( 3, merged.getBone( 4u )._parentIndex );
    SW_EXPECT_TRUE( merged.isAddedBone( 3u ) );

    // 부모의 메시가 쓰는 앞쪽 지문은 그대로이고, 전체 지문은 달라진다.
    SW_EXPECT_EQUAL( base.getHierarchyHash( 3u ), merged.getHierarchyHash( 3u ) );
    SW_EXPECT_NOT_EQUAL( base.getHierarchyHash( 3u ), merged.getHierarchyHash( 5u ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, merged.getHierarchyHash( 6u ) );
    const vector<string>& listBasePath = test::ReflectedFieldRead::readReference<vector<string>>( merged, "_listBasePath" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listBasePath.size() );
    SW_EXPECT_TRUE( listBasePath[0] == "base.skeleton.xml" );
}

/**
 * @brief [SkeletonVariantTest] 호환성 판정 — 부모의 메시는 변형에 걸리고, 변형의 메시는 부모에 걸리지 않으며, 배치가 다른 메시는 본 수가 같아도 지는지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, MeshFitsByBoneLayoutNotByCount )
{
    using Util           = SkeletonVariantTestUtil;
    const Skeleton  base = Util::makeBase();
    SkeletonVariant variant{};
    variant._listAddedBone.push_back( Util::makeAdded( "hair0", "bone2" ) );
    Skeleton merged;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( merged, variant, base, "test" ) );

    MeshSkinBinding baseMesh = MeshSkinBinding::makeIdentity( 3u );
    baseMesh._layoutHash     = base.getHierarchyHash( 3u );
    SW_EXPECT_TRUE( base.canDrawSkinBinding( baseMesh ) );
    SW_EXPECT_TRUE( merged.canDrawSkinBinding( baseMesh ) );

    MeshSkinBinding variantMesh = MeshSkinBinding::makeIdentity( 4u );
    variantMesh._layoutHash     = merged.getHierarchyHash( 4u );
    SW_EXPECT_TRUE( merged.canDrawSkinBinding( variantMesh ) );
    SW_EXPECT_FALSE( base.canDrawSkinBinding( variantMesh ) );

    // 본 수는 같고 이름이 다른 스켈레톤의 메시 — 예전의 본 수 검사로는 조용히 틀리게 스키닝했다.
    Skeleton other;
    (void)other.addBone( hashed_string( "a" ), -1, BoneTransform{} );
    (void)other.addBone( hashed_string( "b" ), 0, BoneTransform{} );
    (void)other.addBone( hashed_string( "c" ), 1, BoneTransform{} );
    MeshSkinBinding otherMesh = MeshSkinBinding::makeIdentity( 3u );
    otherMesh._layoutHash     = other.getHierarchyHash( 3u );
    SW_EXPECT_FALSE( base.canDrawSkinBinding( otherMesh ) );

    // 배치를 따지지 않는 메시(강체 사본)는 본 수만 본다.
    SW_EXPECT_TRUE( base.canDrawSkinBinding( MeshSkinBinding::makeIdentity( 1u ) ) );
    SW_EXPECT_FALSE( base.canDrawSkinBinding( MeshSkinBinding{} ) );
}

/**
 * @brief [SkeletonVariantTest] 잘못된 차이(모르는 본 고치기, 있는 이름 더하기, 모르는 부모, 모르는 소켓 본, 골반 없는 ScaleByPelvisHeight)는 오류이고 내용을 비우는지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, BadDifferencesAreRejected )
{
    using Util          = SkeletonVariantTestUtil;
    const Skeleton base = Util::makeBase();
    Skeleton       merged;

    SkeletonVariant unknownBone{};
    unknownBone._listBoneOverride.push_back( Util::makeOverride( "nope", 2.0f, RetargetTranslationMode::None ) );
    SW_EXPECT_LOG( "Skeleton.VariantOverrideUnknownBone" );
    SW_EXPECT_FALSE( SkeletonTestAccess::applyVariant( merged, unknownBone, base, "test" ) );
    SW_EXPECT_EQUAL( 0u, merged.getBoneCount() );

    SkeletonVariant duplicate{};
    duplicate._listAddedBone.push_back( Util::makeAdded( "bone1", "bone0" ) );
    SkeletonVariant unknownParent{};
    unknownParent._listAddedBone.push_back( Util::makeAdded( "hair0", "nope" ) );
    SW_EXPECT_LOG( "Skeleton.VariantAddedBoneInvalid" );
    SW_EXPECT_FALSE( SkeletonTestAccess::applyVariant( merged, duplicate, base, "test" ) );
    SW_EXPECT_FALSE( SkeletonTestAccess::applyVariant( merged, unknownParent, base, "test" ) );

    SkeletonVariant noPelvis{};
    noPelvis._listBoneOverride.push_back( Util::makeOverride( "bone1", 2.0f, RetargetTranslationMode::ScaleByPelvisHeight ) );
    SW_EXPECT_LOG( "Skeleton.VariantPelvisInvalid" );
    SW_EXPECT_FALSE( SkeletonTestAccess::applyVariant( merged, noPelvis, base, "test" ) );

    SkeletonVariant badSocket{};
    SkeletonSocket  socket{};
    socket._name       = hashed_string( "Hand" );
    socket._parentBone = hashed_string( "nope" );
    badSocket._listSocket.push_back( socket );
    SW_EXPECT_LOG( "Skeleton.SocketNamesUnknownBone" );
    SW_EXPECT_FALSE( SkeletonTestAccess::applyVariant( merged, badSocket, base, "test" ) );
}

/**
 * @brief [SkeletonVariantTest] 비율을 고치면 기준 포즈가 바뀌고, 이동 트랙은 RetargetTranslationMode 대로, 회전 · 크기 트랙은 차이를 곱해 재생되는지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, ClipRulesFollowTranslationMode )
{
    using Util          = SkeletonVariantTestUtil;
    const Skeleton base = test::PlayableTestUtil::makeChainSkeleton( 4u );

    SkeletonVariant variant{};
    variant._pelvisBone = hashed_string( "bone1" );
    variant._listBoneOverride.push_back( Util::makeOverride( "bone1", 2.0f, RetargetTranslationMode::ScaleByPelvisHeight ) ); // 골반 높이 1 → 2
    variant._listBoneOverride.push_back( Util::makeOverride( "bone2", 3.0f, RetargetTranslationMode::None ) );
    SkeletonBoneOverride scaled = Util::makeOverride( "bone3", 1.0f, RetargetTranslationMode::Copy ); // 끝 본이라 골반 높이에 들지 않는다
    scaled._scale               = float3{ 2.0f, 2.0f, 2.0f };
    variant._listBoneOverride.push_back( scaled );
    Skeleton merged;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( merged, variant, base, "test" ) );
    SW_EXPECT_TRUE( merged.hasClipRules() );
    SW_EXPECT_FALSE( base.hasClipRules() );
    SW_EXPECT_NEAR( 2.0f, merged.getBone( 1u )._referencePose._translation._y, 1e-6f );
    SW_EXPECT_NEAR( 3.0f, merged.getBone( 2u )._referencePose._translation._y, 1e-6f );

    BoneTransform sampled{};
    sampled._translation = float3{ 0.0f, 1.5f, 0.0f }; // 부모 기준(1 m)에서 0.5 m 움직인 트랙

    // None — 뼈 길이를 지킨다(기본).
    SW_EXPECT_NEAR( 3.0f, merged.applyClipRule( 2u, sampled )._translation._y, 1e-6f );
    // ScaleByPelvisHeight — 변형 기준(2 m) + 움직인 양(0.5 m) * 골반 높이 비(2).
    SW_EXPECT_NEAR( 3.0f, merged.applyClipRule( 1u, sampled )._translation._y, 1e-6f );
    // Copy — 트랙 값 그대로이고, 크기 차이는 곱한다.
    const BoneTransform copied = merged.applyClipRule( 3u, sampled );
    SW_EXPECT_NEAR( 1.5f, copied._translation._y, 1e-6f );
    SW_EXPECT_NEAR( 2.0f, copied._scale._x, 1e-6f );
}

/**
 * @brief [SkeletonVariantTest] 부모의 클립이 변형에 오류 없이 재생되고(더한 본은 기준 포즈), 메시의 역 바인드로 구한 팔레트가 비율 차이를 그대로 담는지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, BaseClipPlaysOnVariant )
{
    using Util          = SkeletonVariantTestUtil;
    const Skeleton base = Util::makeBase();
    AnimationClip  clip;
    Util::makeClip( base, clip );

    SkeletonVariant variant{};
    variant._listBoneOverride.push_back( Util::makeOverride( "bone1", 2.0f, RetargetTranslationMode::None ) );
    variant._listAddedBone.push_back( Util::makeAdded( "hair0", "bone2" ) );
    Skeleton merged;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( merged, variant, base, "test" ) );

    vector<optional<uint32>> listTrackToBone;
    SW_REQUIRE_TRUE( clip.tryMakeTrackToBoneMap( merged, listTrackToBone ) );
    Pose pose;
    Pose scratchTrackPose;
    pose.setToReference( merged );
    SW_REQUIRE_TRUE( clip.samplePose( merged, 0.5f, listTrackToBone, pose, scratchTrackPose, false ) );
    SW_EXPECT_NEAR( 2.0f, pose.getBoneTransform( 1u )._translation._y, 1e-5f );  // 트랙이 부모 길이(1 m)를 줘도 변형의 뼈 길이다
    SW_EXPECT_NEAR( -0.5f, pose.getBoneTransform( 3u )._translation._y, 1e-5f ); // 더한 본은 클립에 없어 기준 포즈 그대로다

    // 부모 비율로 저작한 메시 한 벌을 변형에 그린다 — 레퍼런스 포즈의 팔레트가 비율 차이(본 2 가 1 m 더 높다)를 낸다.
    vector<float4x4> listInverseBind;
    base.computeReferenceInverseBinds( listInverseBind );
    pose.setToReference( merged );
    vector<float4x4> listModel;
    pose.computeModelSpace( merged.getParentIndices(), listModel );
    vector<float4x4> listPalette;
    Pose::computeSkinPalette( listInverseBind, listModel, listPalette );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listPalette.size() ); // 메시가 쓰는 본만 — 더한 본은 팔레트에 들지 않는다
    SW_EXPECT_NEAR( 0.0f, listPalette[0].getTranslation()._y, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, listPalette[2].getTranslation()._y, 1e-5f );
}

/**
 * @brief [SkeletonVariantTest] 스켈레톤에 없는 본의 트랙은 오류로 알리고 있는 본은 잇는지, 부품으로 선언한 스켈레톤은 오류가 아닌지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, ClipTracksMissingFromSkeletonAreReported )
{
    using Util = SkeletonVariantTestUtil;
    AnimationClip clip;
    Util::makeClip( Util::makeBase(), clip );

    Skeleton                 shorter = test::PlayableTestUtil::makeChainSkeleton( 2u );
    vector<optional<uint32>> listTrackToBone;
    SW_EXPECT_LOG( "AnimationClip.TracksNotInSkeleton" );
    SW_EXPECT_FALSE( clip.tryMakeTrackToBoneMap( shorter, listTrackToBone ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listTrackToBone.size() );
    SW_EXPECT_TRUE( listTrackToBone[1] == 1u );
    SW_EXPECT_FALSE( listTrackToBone[2].has_value() );

    shorter.setPartial( true );
    SW_EXPECT_TRUE( clip.tryMakeTrackToBoneMap( shorter, listTrackToBone ) );
    SW_EXPECT_FALSE( listTrackToBone[2].has_value() );
}

/**
 * @brief [SkeletonVariantTest] 변형 파일의 루트 이름으로 읽기가 갈리고, 평평한 스켈레톤은 소켓 · 부품 선언과 함께 왕복하며 역 바인드를 적지 않는지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, FilesRoundTrip )
{
    using Util = SkeletonVariantTestUtil;
    SkeletonVariant variant{};
    variant._base = "base.skeleton.xml";
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( SkeletonVariantTestAccess::toXML( variant ), "test" ) );
    SW_EXPECT_TRUE( static_cast<bool>( document.getRoot( "SkeletonVariant" ) ) );

    SkeletonVariant withSocket{};
    SkeletonSocket  socket{};
    socket._name       = hashed_string( "Hand" );
    socket._parentBone = hashed_string( "bone2" );
    withSocket._listSocket.push_back( socket );
    withSocket._bPartial = SW_TRUE;
    Skeleton merged;
    SW_REQUIRE_TRUE( SkeletonTestAccess::applyVariant( merged, withSocket, Util::makeBase(), "test" ) );

    const string xml = SkeletonTestAccess::toXML( merged );
    SW_EXPECT_TRUE( xml.find( "_inverseBind" ) == string::npos );
    Skeleton read;
    SW_REQUIRE_TRUE( read.loadFromDetachedText( xml, "test" ) );
    SW_EXPECT_EQUAL( 3u, read.getBoneCount() );
    SW_EXPECT_TRUE( read.isPartial() );
    SW_EXPECT_TRUE( read.findSocket( hashed_string( "Hand" ) ) != nullptr );
    SW_EXPECT_EQUAL( merged.getHierarchyHash( 3u ), read.getHierarchyHash( 3u ) );

    // 소켓의 본이 없는 파일은 읽기 오류다.
    Skeleton     bad;
    const string badXML = "<Skeleton><_listBone><SkeletonBone _name=\"a\" _parentIndex=\"-1\"><_referencePose _translation=\"0,0,0\" _rotation=\"0,0,0,1\" _scale=\"1,1,1\" /></SkeletonBone></_listBone><_listAttachment />"
                          "<_listSocket><SkeletonSocket _name=\"s\" _parentBone=\"nope\"><_localTransform _translation=\"0,0,0\" _rotation=\"0,0,0,1\" _scale=\"1,1,1\" /></SkeletonSocket></_listSocket></Skeleton>";
    SW_EXPECT_LOG( "Skeleton.SocketNamesUnknownBone" );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( badXML, "test" ) );
}

/**
 * @brief [SkeletonVariantTest] 변형의 변형은 공통 `_base` 사슬로 읽어 위 층부터 쌓고(뼈 길이 비율이 곱해진다), 고리는 공통 오류로 멈추는지 검증
 */
SW_TEST_CASE( SkeletonVariantTest, ChainStacksThroughCommonBase )
{
    using Util = SkeletonVariantTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    idBase = test::ScopedScratchDomain::makeID( "chain_base.skeleton.xml" ).str();
    const string                    idMid  = test::ScopedScratchDomain::makeID( "chain_mid.skeleton.xml" ).str();
    const string                    idLoop = test::ScopedScratchDomain::makeID( "chain_loop.skeleton.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "chain_base.skeleton.xml" ), SkeletonTestAccess::toXML( Util::makeBase() ) ).has_value() );

    const auto writeScaled = [&]( const utf8* pFile, const string& baseID )
    {
        SkeletonVariant      variant{};
        SkeletonBoneOverride boneOverride{};
        boneOverride._bone             = hashed_string( "bone1" );
        boneOverride._translationScale = 2.0f;
        variant._base                  = baseID;
        variant._listBoneOverride.push_back( boneOverride );
        return FileUtil::writeFile( domain.makeDiskPath( pFile ), SkeletonVariantTestAccess::toXML( variant ) ).has_value();
    };
    SW_REQUIRE_TRUE( writeScaled( "chain_mid.skeleton.xml", idBase ) );
    SW_REQUIRE_TRUE( writeScaled( "chain_leaf.skeleton.xml", idMid ) );
    SW_REQUIRE_TRUE( writeScaled( "chain_loop.skeleton.xml", idLoop ) );

    const Skeleton                   base  = Util::makeBase();
    const shared_ptr<const Skeleton> pLeaf = SharedAssetCache<Skeleton>::load( test::ScopedScratchDomain::makeID( "chain_leaf.skeleton.xml" ).view() ).snapshot();
    SW_REQUIRE_TRUE( pLeaf != nullptr );
    const Skeleton& leaf = *pLeaf;
    SW_EXPECT_EQUAL( base.getBoneCount(), leaf.getBoneCount() );
    SW_EXPECT_EQUAL( base.getHierarchyHash( base.getBoneCount() ), leaf.getHierarchyHash( base.getBoneCount() ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), test::ReflectedFieldRead::readReference<vector<string>>( leaf, "_listBasePath" ).size() );
    const float3 expected = base.getBone( 1 )._referencePose._translation * 4.0f;
    SW_EXPECT_NEAR( expected._x, leaf.getBone( 1 )._referencePose._translation._x, 0.0001f );
    SW_EXPECT_NEAR( expected._y, leaf.getBone( 1 )._referencePose._translation._y, 0.0001f );

    SW_EXPECT_LOG( "DataInheritance.Cycle" );
    SW_EXPECT_TRUE( SharedAssetCache<Skeleton>::load( idLoop ).snapshot() == nullptr );
}

/**
 * @brief [SkeletonVariantTest] 캐시로 받은 스켈레톤을 쥔 동안 곁 파일(본 LOD · 미러 표)은 캐시에 있다 — 변형은 부모의 것을 쥐고, 파일을 지운 뒤에도 컴포넌트가 받는다
 * @details 결함: 곁 파일은 이름 규칙으로 찾아 미리 읽기가 몰랐고, 스켈레톤을 거는 컴포넌트가 게임 스레드에서 읽었다. 변이: `Skeleton::loadFromAsset` 이 곁 파일을 쥐지 않으면 지운 파일을 읽으려다 진다.
 *          컴포넌트가 걸 때마다 디스크에 파일이 있는지 물으면(예전 길, 캐릭터 하나에 여러 번) 지운 파일을 없는 것으로 보아 마지막 단언이 진다.
 */
SW_TEST_CASE( SkeletonVariantTest, CachedSkeletonHoldsItsSideFiles )
{
    using Util = SkeletonVariantTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    baseID       = test::ScopedScratchDomain::makeID( "side_base.skeleton.xml" ).str();
    const string                    leafID       = test::ScopedScratchDomain::makeID( "side_leaf.skeleton.xml" ).str();
    const string                    boneLODID    = test::ScopedScratchDomain::makeID( "side_base.bonelod.xml" ).str();
    const string                    mirrorID     = test::ScopedScratchDomain::makeID( "side_base.mirrortable.xml" ).str();
    SkeletonVariant                 variant{};
    variant._base = baseID;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "side_base.skeleton.xml" ), SkeletonTestAccess::toXML( Util::makeBase() ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "side_leaf.skeleton.xml" ), SkeletonVariantTestAccess::toXML( variant ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "side_base.bonelod.xml" ), R"(<SkeletonBoneLOD><coreBones><bone name="bone0"/></coreBones></SkeletonBoneLOD>)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "side_base.mirrortable.xml" ),
                                          R"(<SkeletonMirrorTable><_listPair><SkeletonMirrorPair _bone="bone1" _mirroredBone="bone2" /></_listPair></SkeletonMirrorTable>)" )
                         .has_value() );

    const shared_ptr<const Skeleton> pLeaf = SharedAssetCache<Skeleton>::load( leafID ).snapshot();
    SW_REQUIRE_TRUE( pLeaf != nullptr );
    SW_EXPECT_EQUAL( boneLODID, pLeaf->getBoneLODPath() );
    SW_EXPECT_EQUAL( mirrorID, pLeaf->getMirrorTablePath() );
    SW_REQUIRE_TRUE( FileUtil::removeFile( domain.makeDiskPath( "side_base.bonelod.xml" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::removeFile( domain.makeDiskPath( "side_base.mirrortable.xml" ) ).has_value() );
    SW_EXPECT_TRUE( SharedAssetCache<SkeletonBoneLOD>::load( boneLODID ).snapshot() != nullptr );
    SW_EXPECT_TRUE( SharedAssetCache<SkeletonMirrorTable>::load( mirrorID ).snapshot() != nullptr );

    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SkeletalMeshComponent* pUnit   = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr );
    pUnit->setSkeletonPath( leafID );
    SW_EXPECT_TRUE( pUnit->findBoneLOD() != nullptr );
}

/**
 * @brief [SkeletonVariantTest] 팩 쿠커는 변형을 부모 없는 평평한 글로 펼치고, 그 글은 비율 · 더한 본 · 클립 규칙 · 부모 경로까지 원본을 합쳐 읽은 것과 같은지 검증(부모와 루트 형식이 달라도 된다)
 */
SW_TEST_CASE( SkeletonVariantTest, CookFlattensToAPlainSkeleton )
{
    using Util = SkeletonVariantTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    idBase = test::ScopedScratchDomain::makeID( "cook_base.skeleton.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cook_base.skeleton.xml" ), SkeletonTestAccess::toXML( Util::makeBase() ) ).has_value() );

    SkeletonVariant      variant{};
    SkeletonBoneOverride boneOverride{};
    boneOverride._bone             = hashed_string( "bone1" );
    boneOverride._translationScale = 2.0f;
    SkeletonAddedBone added{};
    added._name       = hashed_string( "tail" );
    added._parentBone = hashed_string( "bone2" );
    variant._base     = idBase;
    variant._listBoneOverride.push_back( boneOverride );
    variant._listAddedBone.push_back( added );

    DataInheritanceAssetSource source;
    string                     flatText;
    bool                       bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forPackCook( source ).compose( SkeletonVariantTestAccess::toXML( variant ), "variant", flatText, bComposed ) );
    SW_EXPECT_TRUE( bComposed );
    SW_EXPECT_TRUE( DataInheritance::findBasePath( flatText ).empty() );

    Skeleton fromSource;
    Skeleton fromCooked;
    SW_REQUIRE_TRUE( fromSource.loadFromDetachedText( SkeletonVariantTestAccess::toXML( variant ), "variant" ) );
    SW_REQUIRE_TRUE( fromCooked.loadFromDetachedText( flatText, "cooked" ) );
    SW_EXPECT_EQUAL( fromSource.getBoneCount(), fromCooked.getBoneCount() );
    SW_EXPECT_EQUAL( fromSource.getHierarchyHash( fromSource.getBoneCount() ), fromCooked.getHierarchyHash( fromSource.getBoneCount() ) );
    SW_EXPECT_TRUE( fromCooked.isAddedBone( fromCooked.getBoneCount() - 1 ) );
    SW_EXPECT_FALSE( fromCooked.isAddedBone( 0 ) );
    SW_EXPECT_TRUE( fromCooked.hasClipRules() );
    const vector<string>& listCookedBasePath = test::ReflectedFieldRead::readReference<vector<string>>( fromCooked, "_listBasePath" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listCookedBasePath.size() );
    SW_EXPECT_TRUE( listCookedBasePath[0] == idBase );
    const BoneTransform sampled = fromSource.getBone( 1 )._referencePose;
    SW_EXPECT_NEAR( fromSource.applyClipRule( 1, sampled )._translation._x, fromCooked.applyClipRule( 1, sampled )._translation._x, 0.0001f );

    // 평범한 스켈레톤의 글에는 이 칸이 없다 — 변형을 합친 결과에만 쓴다.
    SW_EXPECT_TRUE( SkeletonTestAccess::toXML( Util::makeBase() ).find( "_listVariantState" ) == string::npos );
}

SW_TEST_FILE_END()
