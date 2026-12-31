#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshSkinBindingTestAccess.h"

SW_TEST_FILE_BEGIN( TestMeshSkinBinding )

using namespace sw;

// 역 바인드와 본 배치 지문은 메시의 값이다 — `.mesh` 왕복과 잘림, 스킨 설정 규칙, 합칠 수 있는지의 판정. 디바이스 없음(nogpu).

namespace
{
    struct MeshSkinBindingTestUtil
    {
        /** @brief 삼각형 하나 · 본 둘의 스킨드 메시 내용입니다. 두 번째 역 바인드는 Y 로 -2 옮깁니다. */
        static MeshAssetData makeData()
        {
            MeshAssetData data{};
            data._listVertex.resize( 3 );
            for ( uint32 vertex = 0; vertex < 3u; ++vertex )
            {
                data._listVertex[vertex]._arrPosition[0] = vertex == 1u ? 1.0f : 0.0f;
                data._listVertex[vertex]._arrPosition[1] = vertex == 2u ? 1.0f : 0.0f;
                data._listVertex[vertex]._arrUV[0]       = data._listVertex[vertex]._arrPosition[0];
                data._listVertex[vertex]._arrUV[1]       = data._listVertex[vertex]._arrPosition[1];
                data._listVertex[vertex]._arrNormal[2]   = 1.0f;
                data._listVertex[vertex]._arrColor[3]    = 1.0f;
            }
            data._listIndex      = vector<uint32>{ 0, 1, 2 };
            data._listSkinVertex = vector<MeshSkinVertex>( 3 );
            data._skinBinding    = makeBinding();
            return data;
        }

        static MeshSkinBinding makeBinding()
        {
            MeshSkinBinding binding{};
            binding._listInverseBind = vector<float4x4>{ float4x4::Identity, float4x4::makeTranslation( 0.0f, -2.0f, 0.0f ) };
            binding._layoutHash      = 0x1122334455667788ull;
            return binding;
        }
    };
} // namespace

/**
 * @brief [MeshSkinBindingTest] `.mesh` 가 역 바인드와 본 배치 지문을 값 그대로 싣고 읽는지 검증
 */
SW_TEST_CASE( MeshSkinBindingTest, AssetRoundTripKeepsInverseBindsAndLayout )
{
    using Util               = MeshSkinBindingTestUtil;
    const MeshAssetData data = Util::makeData();
    vector<uint8>       bytes;
    MeshAssetFormatTestAccess::makeBytes( data, bytes );

    MeshAssetData read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_TRUE( read.hasSkin() );
    SW_EXPECT_EQUAL( 2u, read._skinBinding.getBoneCount() );
    SW_EXPECT_EQUAL( data._skinBinding._layoutHash, read._skinBinding._layoutHash );
    SW_EXPECT_TRUE( MeshSkinBindingTestAccess::matches( read._skinBinding, data._skinBinding ) );
    SW_EXPECT_NEAR( -2.0f, read._skinBinding._listInverseBind[1].getTranslation()._y, 1e-6f );
}

/**
 * @brief [MeshSkinBindingTest] 역 바인드 구간까지 잘린 파일과 판이 다른 파일과 유한하지 않은 역 바인드를 거절하고 내용을 비우는지 검증
 */
SW_TEST_CASE( MeshSkinBindingTest, TruncatedOrBadInverseBindsAreRejected )
{
    using Util = MeshSkinBindingTestUtil;
    vector<uint8> bytes;
    MeshAssetFormatTestAccess::makeBytes( Util::makeData(), bytes );

    MeshAssetData read{};
    // 정점 · 스킨 · 지문 · 역 바인드 · 용접 번호(정점마다 하나) · 인덱스(폭은 정점 수가 정한다)를 모두 합친 길이가 머리의 약속이다 — 한 바이트만 모자라도 진다.
    const size_t skinEnd = MeshAssetFormat::kHeaderSize + 3u * MeshAssetFormat::kVertexSize + 3u * MeshAssetFormat::kSkinVertexSize;
    SW_EXPECT_EQUAL( skinEnd + sizeof( uint64 ) + size_t{ 2 } * MeshAssetFormat::kInverseBindSize + size_t{ 3 + 3 } * MeshAssetFormat::getIndexBytes( 3u ), bytes.size() ); // 정점이 적으면 번호는 uint16
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetDeclaresVertices" );
    SW_EXPECT_FALSE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size() - 1u, read ) );
    SW_EXPECT_FALSE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), skinEnd + sizeof( uint64 ), read ) );
    SW_EXPECT_FALSE( read.hasSkin() );

    vector<uint8> badValue                    = bytes;
    badValue[skinEnd + sizeof( uint64 ) + 3u] = 0x7F; // 첫 칸의 지수를 모두 켠다
    badValue[skinEnd + sizeof( uint64 ) + 2u] = 0xC0;
    SW_EXPECT_LOG( "MeshAssetFormat.MeshAssetNonFinite" );
    SW_EXPECT_FALSE( MeshAssetFormatTestAccess::readFromBytes( badValue.data(), badValue.size(), read ) );
    SW_EXPECT_TRUE( read._listVertex.empty() );

    vector<uint8> otherVersion = bytes;
    otherVersion[4]            = uint8{ 0xFF };
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_FALSE( MeshAssetFormatTestAccess::readFromBytes( otherVersion.data(), otherVersion.size(), read ) );
}

/**
 * @brief [MeshSkinBindingTest] 역 바인드가 없거나 정점 수가 다르거나 관절이 본 수 밖인 스킨, 범위 밖 정점을 움직이는 모프는 오류와 함께 받지 않고, 본 수는 역 바인드 수인지 검증
 */
SW_TEST_CASE( MeshSkinBindingTest, SetSkinRequiresInverseBinds )
{
    using Util            = MeshSkinBindingTestUtil;
    MeshAssetData    data = Util::makeData();
    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) ) );

    SW_EXPECT_LOG( "Mesh.MeshSkinMismatch" );
    SW_EXPECT_FALSE( mesh->setSkin( vector<MeshSkinVertex>( 3 ), MeshSkinBinding{} ) );
    SW_EXPECT_FALSE( mesh->hasSkin() );
    SW_EXPECT_LOG( "Mesh.MeshSkinMismatch" );
    SW_EXPECT_FALSE( mesh->setSkin( vector<MeshSkinVertex>( 2 ), Util::makeBinding() ) );
    SW_EXPECT_FALSE( mesh->hasSkin() );
    SW_EXPECT_EQUAL( 0u, mesh->getSkinBoneCount() );
    vector<MeshSkinVertex> listBadJoint( 3 );
    listBadJoint[1]._arrJoint[0] = 2; // 본은 둘이다
    SW_EXPECT_LOG( "Mesh.MeshSkinMismatch" );
    SW_EXPECT_FALSE( mesh->setSkin( std::move( listBadJoint ), Util::makeBinding() ) );
    SW_EXPECT_FALSE( mesh->hasSkin() );
    SW_EXPECT_TRUE( mesh->setSkin( vector<MeshSkinVertex>( 3 ), Util::makeBinding() ) );
    SW_EXPECT_TRUE( mesh->hasSkin() );
    SW_EXPECT_EQUAL( 2u, mesh->getSkinBoneCount() );

    MeshMorphTarget outside{};
    outside._listDelta.push_back( MeshMorphTarget::Delta{
        3u, float3{ 1.0f, 0.0f, 0.0f },
        float3{}
    } );
    SW_EXPECT_LOG( "Mesh.MeshMorphDeltaOutOfRange" );
    SW_EXPECT_FALSE( mesh->setMorphTargets( vector<MeshMorphTarget>{ outside } ) );
    SW_EXPECT_EQUAL( 0u, mesh->getMorphTargetCount() );
}

/**
 * @brief [MeshSkinBindingTest] 합칠 수 있는지의 판정 — 본 수 · 지문 · 역 바인드가 달라도 지고, 배치를 따지지 않는 묶음은 어느 지문과도 맞는지 검증
 */
SW_TEST_CASE( MeshSkinBindingTest, MatchesComparesLayoutAndInverseBinds )
{
    using Util                 = MeshSkinBindingTestUtil;
    const MeshSkinBinding base = Util::makeBinding();

    MeshSkinBinding otherLayout = base;
    otherLayout._layoutHash     = 7u;
    SW_EXPECT_FALSE( MeshSkinBindingTestAccess::matches( base, otherLayout ) );

    MeshSkinBinding anyLayout = base;
    anyLayout._layoutHash     = MeshSkinBinding::kAnyLayout;
    SW_EXPECT_TRUE( MeshSkinBindingTestAccess::matches( base, anyLayout ) );

    MeshSkinBinding otherBind     = base;
    otherBind._listInverseBind[1] = float4x4::makeTranslation( 0.0f, -2.5f, 0.0f );
    SW_EXPECT_FALSE( MeshSkinBindingTestAccess::matches( base, otherBind ) );
    // 정점이 쓰지 않는 본의 차이는 같은 그림이다. 쓰는 본이 다르면 다른 그림이다.
    vector<MeshSkinVertex> listOnBoneZero( 1 );
    MeshSkinBinding        otherUnusedBone = base;
    otherUnusedBone._listInverseBind[1]._11 += 1.0f;
    SW_EXPECT_TRUE( base.matchesForVertices( otherUnusedBone, listOnBoneZero ) );
    listOnBoneZero[0]._arrJoint[0] = 1;
    SW_EXPECT_FALSE( base.matchesForVertices( otherUnusedBone, listOnBoneZero ) );

    MeshSkinBinding fewerBones = base;
    fewerBones._listInverseBind.pop_back();
    SW_EXPECT_FALSE( MeshSkinBindingTestAccess::matches( base, fewerBones ) );
}

/**
 * @brief [MeshSkinBindingTest] 본 수가 다른 바인드 자세로는 옮기기 행렬을 만들지 않는다. 짧은 쪽 목록 밖을 읽게 된다
 */
SW_TEST_CASE( MeshSkinBindingTest, RebindNeedsSameBoneCount )
{
    using Util                 = MeshSkinBindingTestUtil;
    const MeshSkinBinding base = Util::makeBinding();
    MeshSkinBinding       fewerBones = base;
    fewerBones._listInverseBind.pop_back();
    SW_EXPECT_FALSE( base.makeRebindMatrices( fewerBones ).has_value() );
    SW_EXPECT_FALSE( fewerBones.makeRebindMatrices( base ).has_value() );

    const expected<vector<float4x4>> listSame = base.makeRebindMatrices( base );
    SW_REQUIRE_TRUE( listSame.has_value() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listSame->size() );
}

/**
 * @brief [MeshSkinBindingTest] 기하 설정이 지면 스킨 · 구간 · 모프도 비워 빈 메시에 옛 정점 번호가 남지 않고, 내용 교체는 옛 스킨 · 모프를 지운다
 */
SW_TEST_CASE( MeshSkinBindingTest, FailedGeometryDropsSkinSectionsAndMorphs )
{
    using Util            = MeshSkinBindingTestUtil;
    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->replaceContent( Util::makeData() ) );
    SW_REQUIRE_TRUE( mesh->hasSkin() );
    MeshSection section{};
    section._name       = hashed_string( "Body" );
    section._indexCount = 3;
    SW_REQUIRE_TRUE( mesh->setSections( vector<MeshSection>{ section } ) );
    MeshMorphTarget target{};
    target._listDelta.push_back( MeshMorphTarget::Delta{} );
    SW_REQUIRE_TRUE( mesh->setMorphTargets( vector<MeshMorphTarget>{ target } ) );
    SW_REQUIRE_EQUAL( 1u, mesh->getMorphTargetCount() );

    SW_EXPECT_LOG( "Mesh.MeshIndicesOutOfRange" );
    SW_EXPECT_FALSE( mesh->setGeometryWithTangents( vector<MeshVertex>( 3 ), vector<uint32>{ 0, 1, 7 } ) );
    SW_EXPECT_FALSE( mesh->hasSkin() );
    SW_EXPECT_EQUAL( 0u, mesh->getSkinBoneCount() );
    SW_EXPECT_TRUE( mesh->getSections().empty() );
    SW_EXPECT_EQUAL( 0u, mesh->getMorphTargetCount() );

    // 스킨 없는 내용으로 바꾸면 옛 스킨이 남지 않는다(핫 리로드가 스킨을 뺀 파일을 다시 읽은 경우).
    SW_REQUIRE_TRUE( mesh->replaceContent( Util::makeData() ) );
    MeshAssetData rigidData = Util::makeData();
    rigidData._listSkinVertex.clear();
    rigidData._skinBinding = MeshSkinBinding{};
    SW_REQUIRE_TRUE( mesh->replaceContent( std::move( rigidData ) ) );
    SW_EXPECT_FALSE( mesh->hasSkin() );
}

/**
 * @brief [MeshSkinBindingTest] 성공한 기하 설정도 정점 수가 바뀌면 스킨 · 모프를, 인덱스 수가 바뀌면 구간을 떼고, 수가 같으면 두는지 검증(옛 번호가 새 기하 밖을 가리키지 않는다)
 */
SW_TEST_CASE( MeshSkinBindingTest, ResizedGeometryDropsStaleSkinSectionsAndMorphs )
{
    using Util            = MeshSkinBindingTestUtil;
    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->replaceContent( Util::makeData() ) );
    MeshSection section{};
    section._name       = hashed_string( "Body" );
    section._indexCount = 3;
    SW_REQUIRE_TRUE( mesh->setSections( vector<MeshSection>{ section } ) );
    MeshMorphTarget target{};
    target._listDelta.push_back( MeshMorphTarget::Delta{
        2u, float3{ 1.0f, 0.0f, 0.0f },
        float3{}
    } );
    SW_REQUIRE_TRUE( mesh->setMorphTargets( vector<MeshMorphTarget>{ target } ) );

    // 같은 수의 정점 · 인덱스는 값만 고친 갱신이다 — 스킨 · 구간 · 모프가 그대로다.
    SW_REQUIRE_TRUE( mesh->setGeometryWithTangents( vector<MeshVertex>( 3 ), vector<uint32>{ 0, 1, 2 } ) );
    SW_EXPECT_TRUE( mesh->hasSkin() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), mesh->getSections().size() );
    SW_EXPECT_EQUAL( 1u, mesh->getMorphTargetCount() );

    // 정점 셋 · 인덱스 여섯으로 바꾸면 구간만 떼고(인덱스 수가 바뀜), 정점을 넷으로 바꾸면 스킨 · 모프도 뗀다.
    SW_REQUIRE_TRUE( mesh->setGeometryWithTangents( vector<MeshVertex>( 3 ), vector<uint32>{ 0, 1, 2, 2, 1, 0 } ) );
    SW_EXPECT_TRUE( mesh->getSections().empty() );
    SW_EXPECT_TRUE( mesh->hasSkin() );
    SW_REQUIRE_TRUE( mesh->setGeometryWithTangents( vector<MeshVertex>( 4 ), vector<uint32>{ 0, 1, 2, 2, 1, 3 } ) );
    SW_EXPECT_FALSE( mesh->hasSkin() );
    SW_EXPECT_EQUAL( 0u, mesh->getSkinBoneCount() );
    SW_EXPECT_EQUAL( 0u, mesh->getMorphTargetCount() );
}

SW_TEST_FILE_END()
