/**
 * @file TestAnimationBoneArena.cpp
 * @brief 애니메이션 본 아레나의 주소 안정 · 수명과, 아레나를 쓰는 `Pose` · `AnimationMatrixArray` 의 저장소 규칙을 확인합니다.
 */
#include "pch.h"

#include "Engine/Animation/Skeletal/AnimationBoneArena.h"
#include "Engine/Animation/Skeletal/Pose.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationBoneArena )

using namespace sw;

SW_TEST_CASE( AnimationBoneArenaTest, BlocksKeepTheirAddressWhileTheArenaGrows )
{
    constexpr size_t                     kByteSize   = 80 * sizeof( float4x4 );
    constexpr uint32                     kBlockCount = 100; // 페이지 여러 장
    const shared_ptr<AnimationBoneArena> pArena      = sw::make_shared<AnimationBoneArena>();
    vector<AnimationBoneBlock>           listBlock;
    vector<uint8*>                       listAddress;
    for ( uint32 index = 0; index < kBlockCount; ++index )
    {
        listBlock.push_back( AnimationBoneBlock{ pArena, kByteSize } );
        listAddress.push_back( listBlock.back().data() );
        listBlock.back().data()[0]             = static_cast<uint8>( index );
        listBlock.back().data()[kByteSize - 1] = static_cast<uint8>( index );
    }
    for ( uint32 index = 0; index < kBlockCount; ++index )
    {
        SW_EXPECT_TRUE( listBlock[index].data() == listAddress[index] ); // 블록 객체가 옮겨져도 저장소는 그대로다
        SW_EXPECT_TRUE( reinterpret_cast<uintptr_t>( listAddress[index] ) % AnimationBoneArena::kAlignment == 0 );
        SW_EXPECT_EQUAL( static_cast<uint32>( static_cast<uint8>( index ) ), static_cast<uint32>( listAddress[index][0] ) );
        SW_EXPECT_EQUAL( static_cast<uint32>( static_cast<uint8>( index ) ), static_cast<uint32>( listAddress[index][kByteSize - 1] ) );
    }
}

SW_TEST_CASE( AnimationBoneArenaTest, BlockKeepsItsArenaAlive )
{
    shared_ptr<AnimationBoneArena>     pArena = sw::make_shared<AnimationBoneArena>();
    const weak_ptr<AnimationBoneArena> pWatch = pArena;
    {
        AnimationBoneBlock block{ pArena, AnimationBoneArena::kPageBytes * 2 }; // 페이지보다 큰 블록
        pArena.reset();
        SW_EXPECT_FALSE( pWatch.expired() );
        block.data()[block.size() - 1] = 1;
    }
    SW_EXPECT_TRUE( pWatch.expired() );
}

SW_TEST_CASE( AnimationBoneArenaTest, PoseKeepsItsStorageAcrossCopies )
{
    const shared_ptr<AnimationBoneArena> pArena = sw::make_shared<AnimationBoneArena>();
    Pose                                 pose;
    pose.resize( 3 );
    pose.getTranslationData()[2] = float3{ 1.0f, 2.0f, 3.0f };
    pose.setArena( pArena ); // 값은 남는다
    SW_EXPECT_NEAR( 3.0f, pose.getTranslations()[2]._z, 1e-6f );

    Pose copy = pose;
    SW_EXPECT_TRUE( copy.getTranslationData() != pose.getTranslationData() );
    SW_EXPECT_NEAR( 2.0f, copy.getTranslations()[2]._y, 1e-6f );

    const float3* pAddress      = pose.getTranslationData();
    copy.getTranslationData()[0] = float3{ 4.0f, 0.0f, 0.0f };
    pose                         = copy;
    SW_EXPECT_TRUE( pose.getTranslationData() == pAddress );
    SW_EXPECT_NEAR( 4.0f, pose.getTranslations()[0]._x, 1e-6f );

    pose = std::move( copy ); // 저장소가 다르면 옮기지 않고 복사한다
    SW_EXPECT_TRUE( pose.getTranslationData() == pAddress );

    pose.resize( 1 );
    pose.resize( 3 ); // 용량 안이라 주소가 그대로이고, 다시 늘어난 본은 단위 변환이다
    SW_EXPECT_TRUE( pose.getTranslationData() == pAddress );
    SW_EXPECT_NEAR( 0.0f, pose.getTranslations()[2]._z, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, pose.getScales()[2]._x, 1e-6f );
}

SW_TEST_CASE( AnimationBoneArenaTest, MatrixArrayKeepsCapacityAndValues )
{
    const shared_ptr<AnimationBoneArena> pArena = sw::make_shared<AnimationBoneArena>();
    AnimationMatrixArray                 matrices;
    matrices.resize( 4 );
    matrices[3] = float4x4::makeTrs( float3{ 5.0f, 0.0f, 0.0f }, quaternion::Identity, float3{ 1.0f, 1.0f, 1.0f } );
    matrices.setArena( pArena );
    SW_EXPECT_NEAR( 5.0f, matrices[3].getTranslation()._x, 1e-6f );

    const float4x4* pAddress = matrices.data();
    matrices.resize( 1 );
    matrices.resize( 4 );
    SW_EXPECT_TRUE( matrices.data() == pAddress );
    SW_EXPECT_NEAR( 0.0f, matrices[3].getTranslation()._x, 1e-6f ); // 다시 늘어난 원소는 단위 행렬이다
    SW_EXPECT_EQUAL( size_t{ 4 }, matrices.view().size() );
}

SW_TEST_FILE_END()
