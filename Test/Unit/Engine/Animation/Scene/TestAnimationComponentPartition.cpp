// AnimationComponentPartitionTest — 애니메이션 성분의 증분 갱신: 등록 · 해제 · 의존 변경 뒤 성분이 전체를 다시 지은 것과 같고, 닿지 않은 성분은 다시 짓지 않는다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Foundation/Reflection/ReflectedFieldRead.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationComponentPartition )

using namespace sw;

namespace
{
    struct AnimationComponentPartitionTestInternal
    {
        static constexpr utf8 kAllField[]     = "_componentAll";
        static constexpr utf8 kRebuiltField[] = "_componentScratchRebuilt";

        static const AnimationSubsystem::ComponentPartition& getPartition( const AnimationSubsystem& animation, const utf8* pField )
        {
            return ReflectedFieldRead::readReference<AnimationSubsystem::ComponentPartition>( animation, pField );
        }

        static vector<SkeletalMeshComponent*> addUnits( GameObjectManager& manager, uint32 count )
        {
            vector<SkeletalMeshComponent*> listMesh;
            for ( uint32 index = 0; index < count; ++index )
            {
                listMesh.push_back( manager.createGameObject( hashed_string( "Unit" ) )->addComponent<SkeletalMeshComponent>() );
            }
            return listMesh;
        }

        /** @brief 지금 등록된 유닛과 의존으로 처음부터 지은 성분과 시스템의 성분 · "아래 유닛이 있음" 표시가 같으면 true 입니다. */
        static bool isSameAsFullBuild( GameObjectManager& manager, const AnimationSubsystem& animation )
        {
            const vector<SkeletalMeshComponent*>&      listMesh = animation.getSkeletalMeshes();
            vector<AnimationSubsystem::DependencyEdge> listEdge;
            vector<uint8>                              listHasDependents( listMesh.size(), SW_FALSE );
            for ( uint32 dependentIndex = 0; dependentIndex < static_cast<uint32>( listMesh.size() ); ++dependentIndex )
            {
                for ( const TComponentHandle<SkeletalMeshComponent> handle : listMesh[dependentIndex]->getAnimationDependencies() )
                {
                    SkeletalMeshComponent* const pUpstream = manager.resolveComponent( handle );
                    const optional<uint32>       found     = VectorUtil::findIndex<uint32>( listMesh, pUpstream );
                    if ( found.has_value() == false )
                        continue;
                    listEdge.push_back( AnimationSubsystem::DependencyEdge{ *found, dependentIndex } );
                    listHasDependents[*found] = SW_TRUE;
                }
            }
            AnimationSubsystem::ComponentPartition          expected;
            AnimationSubsystem::ComponentPartition::Builder builder;
            builder.build( expected, listMesh, listEdge );

            const AnimationSubsystem::ComponentPartition& actual = getPartition( animation, kAllField );
            bool                                          bSame  = expected.getComponentCount() == actual.getComponentCount() &&
                         expected.getSkeletalMeshCount() == actual.getSkeletalMeshCount() && expected.getMaxComponentSize() == actual.getMaxComponentSize();
            for ( uint32 componentIndex = 0; bSame && componentIndex < expected.getComponentCount(); ++componentIndex )
            {
                bSame = expected.getComponentEnd( componentIndex ) == actual.getComponentEnd( componentIndex );
            }
            for ( uint32 slot = 0; bSame && slot < expected.getSkeletalMeshCount(); ++slot )
            {
                bSame = expected.getSkeletalMeshes()[slot] == actual.getSkeletalMeshes()[slot];
            }
            for ( size_t index = 0; bSame && index < listMesh.size(); ++index )
            {
                bSame = listMesh[index]->hasAnimationDependents() == ( listHasDependents[index] == SW_TRUE );
            }
            return bSame;
        }
    };
} // namespace

/** @brief [AnimationComponentPartitionTest] 바뀐 유닛이 닿는 성분만 다시 짓고, 바뀐 것이 없는 프레임은 짓지 않는다 */
SW_TEST_CASE( AnimationComponentPartitionTest, OnlyChangedComponentsAreRebuilt )
{
    using Internal = AnimationComponentPartitionTestInternal;
    GameObjectManager              manager;
    AnimationSubsystem&            animation = manager.getSubsystem<AnimationSubsystem>();
    vector<SkeletalMeshComponent*> listMesh  = Internal::addUnits( manager, 6 );
    listMesh[1]->setLeaderPose( listMesh[0] );
    listMesh[3]->setLeaderPose( listMesh[2] );
    SW_REQUIRE_EQUAL( 6u, animation.getSkeletalMeshCount() );
    const GameSeconds step{ 1.0f / 60.0f };
    animation.update( step );
    SW_EXPECT_EQUAL( 6u, Internal::getPartition( animation, Internal::kRebuiltField ).getSkeletalMeshCount() );
    SW_EXPECT_TRUE( Internal::isSameAsFullBuild( manager, animation ) );

    listMesh[3]->setLeaderPose( nullptr );
    animation.update( step );
    SW_EXPECT_EQUAL( 2u, Internal::getPartition( animation, Internal::kRebuiltField ).getSkeletalMeshCount() );
    SW_EXPECT_TRUE( Internal::isSameAsFullBuild( manager, animation ) );

    // 바뀐 것이 없으면 짓지 않는다 — 지었다면 지난 결과가 남아 있지 않다
    animation.update( step );
    SW_EXPECT_EQUAL( 2u, Internal::getPartition( animation, Internal::kRebuiltField ).getSkeletalMeshCount() );

    (void)Internal::addUnits( manager, 1 );
    animation.update( step );
    SW_EXPECT_EQUAL( 1u, Internal::getPartition( animation, Internal::kRebuiltField ).getSkeletalMeshCount() );
    SW_EXPECT_TRUE( Internal::isSameAsFullBuild( manager, animation ) );

    animation.unregisterMesh( listMesh[1] );
    animation.update( step );
    SW_EXPECT_EQUAL( 1u, Internal::getPartition( animation, Internal::kRebuiltField ).getSkeletalMeshCount() );
    SW_EXPECT_TRUE( Internal::isSameAsFullBuild( manager, animation ) );
}

/**
 * @brief [AnimationComponentPartitionTest] 고른 유닛만 담아도 차례와 성분 경계가 그대로이고, 고른 유닛이 없는 성분은 빠진다
 * @details 변이: 빈 성분을 남기면 성분 수가 넷이 되고, 앞서 담은 것을 비우지 않으면 적게 고른 두 번째 · 세 번째 결과에 옛 유닛 · 최대 크기가 남는다.
 */
SW_TEST_CASE( AnimationComponentPartitionTest, AssignSelectedKeepsOrderAndDropsEmptyComponents )
{
    using Internal = AnimationComponentPartitionTestInternal;
    GameObjectManager                               manager;
    const vector<SkeletalMeshComponent*>            listMesh = Internal::addUnits( manager, 6 );
    const vector<AnimationSubsystem::DependencyEdge> listEdge{
        AnimationSubsystem::DependencyEdge{0, 1},
        AnimationSubsystem::DependencyEdge{3, 4}
    };
    AnimationSubsystem::ComponentPartition          source; // [0 1] [2] [3 4] [5]
    AnimationSubsystem::ComponentPartition::Builder builder;
    builder.build( source, listMesh, listEdge );
    SW_REQUIRE_EQUAL( 4u, source.getComponentCount() );

    AnimationSubsystem::ComponentPartition selected;
    selected.assignSelected( source, vector<uint8>( 6, uint8( 1 ) ) );
    SW_EXPECT_EQUAL( 4u, selected.getComponentCount() );
    SW_EXPECT_TRUE( selected.getSkeletalMeshes() == source.getSkeletalMeshes() );

    selected.assignSelected( source, vector<uint8>{ 1, 3, 0, 0, 1, 0 } ); // 0 이 아니면 고른 것이다
    SW_REQUIRE_EQUAL( 2u, selected.getComponentCount() );
    SW_EXPECT_TRUE( selected.getSkeletalMeshes() == ( vector<SkeletalMeshComponent*>{ listMesh[0], listMesh[1], listMesh[4] } ) );
    SW_EXPECT_EQUAL( 0u, selected.getComponentStart( 0 ) );
    SW_EXPECT_EQUAL( 2u, selected.getComponentEnd( 0 ) );
    SW_EXPECT_EQUAL( 3u, selected.getComponentEnd( 1 ) );
    SW_EXPECT_EQUAL( 2u, selected.getMaxComponentSize() );

    selected.assignSelected( source, vector<uint8>{ 0, 0, 0, 0, 0, 1 } );
    SW_EXPECT_EQUAL( 1u, selected.getComponentCount() );
    SW_EXPECT_EQUAL( 1u, selected.getMaxComponentSize() );

    selected.assignSelected( source, vector<uint8>( 6, uint8( 0 ) ) );
    SW_EXPECT_EQUAL( 0u, selected.getComponentCount() );
    SW_EXPECT_EQUAL( 0u, selected.getSkeletalMeshCount() );
    SW_EXPECT_EQUAL( 0u, selected.getMaxComponentSize() );
}

/** @brief [AnimationComponentPartitionTest] 위 유닛이 나중에 등록되면 먼저 등록한 아래 유닛과 다시 이어진다 */
SW_TEST_CASE( AnimationComponentPartitionTest, UpstreamRegisteredLaterIsLinked )
{
    using Internal = AnimationComponentPartitionTestInternal;
    GameObjectManager              manager;
    AnimationSubsystem&            animation = manager.getSubsystem<AnimationSubsystem>();
    vector<SkeletalMeshComponent*> listMesh  = Internal::addUnits( manager, 3 );
    listMesh[1]->setLeaderPose( listMesh[0] );
    const GameSeconds step{ 1.0f / 60.0f };
    animation.update( step );

    animation.unregisterMesh( listMesh[0] );
    animation.update( step );
    SW_EXPECT_TRUE( Internal::isSameAsFullBuild( manager, animation ) );

    animation.registerMesh( listMesh[0] );
    animation.update( step );
    SW_EXPECT_EQUAL( 2u, Internal::getPartition( animation, Internal::kAllField ).getComponentCount() );
    SW_EXPECT_TRUE( Internal::isSameAsFullBuild( manager, animation ) );
}

/** @brief [AnimationComponentPartitionTest] 등록 · 해제 · 리더 · 의존을 섞어 바꿔도 증분 결과가 전체 재구성과 같다 */
SW_TEST_CASE( AnimationComponentPartitionTest, RandomChangesMatchFullBuild )
{
    using Internal = AnimationComponentPartitionTestInternal;
    constexpr uint32               kUnitCount = 16;
    constexpr uint32               kStepCount = 400;
    GameObjectManager              manager;
    AnimationSubsystem&            animation = manager.getSubsystem<AnimationSubsystem>();
    vector<SkeletalMeshComponent*> listMesh  = Internal::addUnits( manager, kUnitCount );
    DeterministicRandom32          random{ 0x2545F491u };
    vector<SkeletalMeshComponent*> listLeader( kUnitCount, nullptr );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        // 한 번의 평가에 변경 여럿이 쌓인다
        const uint32 changeCount = 1u + random.nextUint() % 3u;
        for ( uint32 change = 0; change < changeCount; ++change )
        {
            // 아래 유닛은 늘 번호가 작은 유닛만 읽는다 — 고리는 데이터 오류라 만들지 않는다
            const uint32 dependent = 1u + random.nextUint() % ( kUnitCount - 1u );
            const uint32 upstream  = random.nextUint() % dependent;
            switch ( random.nextUint() % 6u )
            {
                case 0:
                {
                    animation.unregisterMesh( listMesh[upstream] );
                    break;
                }
                case 1:
                {
                    animation.registerMesh( listMesh[upstream] );
                    break;
                }
                case 2:
                {
                    listLeader[dependent] = listMesh[upstream];
                    listMesh[dependent]->setLeaderPose( listLeader[dependent] );
                    break;
                }
                case 3:
                {
                    listLeader[dependent] = nullptr;
                    listMesh[dependent]->setLeaderPose( nullptr );
                    break;
                }
                case 4:
                {
                    listMesh[dependent]->addAnimationDependency( listMesh[upstream] );
                    break;
                }
                default:
                {
                    // 리더의 의존만 빼면 순서 없이 리더 포즈를 읽는다
                    if ( listLeader[dependent] != listMesh[upstream] )
                        listMesh[dependent]->removeAnimationDependency( listMesh[upstream] );
                    break;
                }
            }
        }
        animation.update( GameSeconds{ 1.0f / 60.0f } );
        SW_REQUIRE_TRUE( Internal::isSameAsFullBuild( manager, animation ) );
    }
}

SW_TEST_FILE_END()
