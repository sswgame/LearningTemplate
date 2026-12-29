// SceneSubsystemAccessTest — 씬 서브시스템 등록 줄의 갱신 접근 선언을 매니저가 다른 서비스의 넘긴 일(창)과 견주는지 본다.
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSceneSubsystemAccess )

using namespace sw;

namespace
{
    /** @brief 아무것도 하지 않는 서비스입니다. 등록 줄만 시험한다. */
    class AccessTestSubsystem final : public ISceneSubsystem
    {
    public:
        explicit AccessTestSubsystem( GameObjectManager& manager ) { (void)manager; }
        SW_SUBSYSTEM_NAME( "AccessTestSubsystem", MemoryTag::Scene );
        void        onSceneCleared() override {}
    };

    /** @brief 같은 모양의 둘째 서비스입니다(씬 범위는 타입으로 찾으므로 타입이 달라야 한다). */
    class AccessTestJobSubsystem final : public ISceneSubsystem
    {
    public:
        explicit AccessTestJobSubsystem( GameObjectManager& manager ) { (void)manager; }
        SW_SUBSYSTEM_NAME( "AccessTestJobSubsystem", MemoryTag::Scene );
        void        onSceneCleared() override {}
        FrameJob*   findFrameJob() override { return &_job; }

    private:
        FrameJob _job{ "AccessTestJob" };
    };
} // namespace

/** @brief [SceneSubsystemAccessTest] 넘긴 일이 쓰는 데이터를 그 창 안의 단계에서 고치는 갱신은 매니저를 만들 때 오류다 — 겹치지 않는 선언은 조용하다 */
SW_TEST_CASE( SceneSubsystemAccessTest, UpdateInsideFrameJobWindowIsChecked )
{
    // 일: Navigation 단계 끝에 넘겨 FlushPostAnimation 앞에서 마친다(그 사이 Animation 단계가 돈다). 일은 HitRecord 를 쓴다.
    const SceneSubsystemRegistration jobLine{ "AccessTestJobSubsystem", &SceneSubsystemRegistration::createSubsystem<AccessTestJobSubsystem>, SceneFrameStep::Navigation, SceneFrameAccess{}, SceneFrameStep::FlushPostAnimation,
                                              SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::HitRecord }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) };
    const Subscription jobScope = SceneSubsystemRegistry::subscribeEntry( &jobLine );
    SW_REQUIRE_TRUE( jobScope.isActive() );
    {
        const SceneSubsystemRegistration quietLine{ "AccessTestSubsystem", &SceneSubsystemRegistration::createSubsystem<AccessTestSubsystem>, SceneFrameStep::Animation,
                                                    SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::AnimatorState }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ), nullopt, SceneFrameAccess{} };
        const Subscription quietScope = SceneSubsystemRegistry::subscribeEntry( &quietLine );
        SW_REQUIRE_TRUE( quietScope.isActive() );
        GameObjectManager                 manager; // 겹치지 않는다 — 로그가 없다
    }
    {
        const SceneSubsystemRegistration racingLine{ "AccessTestSubsystem", &SceneSubsystemRegistration::createSubsystem<AccessTestSubsystem>, SceneFrameStep::Animation,
                                                     SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::HitRecord } ), nullopt, SceneFrameAccess{} };
        const Subscription racingScope = SceneSubsystemRegistry::subscribeEntry( &racingLine );
        SW_REQUIRE_TRUE( racingScope.isActive() );
        SW_EXPECT_LOG( "GameObjectManager.ServiceUpdateDuringFrameJob" );
        GameObjectManager manager; // 일이 쓰는 것을 창 안에서 읽는다
    }
}

/** @brief [SceneSubsystemAccessTest] 다음 프레임에 마치는 일은 씬 접근 선언이 비어야 한다 — 비면 조용하고, 적으면 매니저를 만들 때 오류다 */
SW_TEST_CASE( SceneSubsystemAccessTest, NextFrameJobMustDeclareNoSceneAccess )
{
    {
        const SceneSubsystemRegistration  copyLine{ "AccessTestJobSubsystem", &SceneSubsystemRegistration::createSubsystem<AccessTestJobSubsystem>, SceneFrameStep::FlushEnd, SceneFrameAccess{}, SceneFrameStep::FlushEnd, SceneFrameAccess{} };
        const Subscription copyScope = SceneSubsystemRegistry::subscribeEntry( &copyLine );
        SW_REQUIRE_TRUE( copyScope.isActive() );
        GameObjectManager                 manager; // 사본만 읽는다 — 로그가 없다
    }
    const SceneSubsystemRegistration liveLine{ "AccessTestJobSubsystem", &SceneSubsystemRegistration::createSubsystem<AccessTestJobSubsystem>, SceneFrameStep::FlushEnd, SceneFrameAccess{}, SceneFrameStep::FlushEnd,
                                               SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{} ) };
    const Subscription liveScope = SceneSubsystemRegistry::subscribeEntry( &liveLine );
    SW_REQUIRE_TRUE( liveScope.isActive() );
    SW_EXPECT_LOG( "GameObjectManager.NextFrameJobAccess" );
    GameObjectManager manager;
}

/**
 * @brief [SceneSubsystemAccessTest] 프레임 일을 띄우는 서비스는 같은 단계(`FlushEnd`)의 다른 서비스보다 먼저 돈다 — 띄운 일이 뒤 서비스의 직렬 일과 겹친다
 * @details 변이: `GameObjectManager` 가 의존을 더하지 않으면 이름순이라 `FractureLeafShapeCacheSubsystem` 이 앞에 선다.
 */
SW_TEST_CASE( SceneSubsystemAccessTest, JobServicesRunBeforePlainServicesOfTheStep )
{
    const GameObjectManager    manager;
    const SubsystemCollection& scope = manager.getSceneScope();
    const vector<uint32>&      listOrder = scope.getInitializeOrder();
    size_t                     lastJobAt{ 0 };
    size_t                     firstPlainAt{ listOrder.size() };
    uint32                     jobCount{ 0 };
    for ( size_t position = 0; position < listOrder.size(); ++position )
    {
        const string_view name{ scope.getSubsystem( listOrder[position] ).getSubsystemName() };
        const bool        bJob   = name == "MeshLODSubsystem" || name == "TextureStreamingSubsystem";
        const bool        bPlain = name == "FractureLeafShapeCacheSubsystem" || name == "NetObjectTableSubsystem" || name == "SurfaceDeformSubsystem";
        if ( bJob )
        {
            lastJobAt = position;
            ++jobCount;
        }
        if ( bPlain && position < firstPlainAt )
            firstPlainAt = position;
    }
    SW_REQUIRE_EQUAL( 2u, jobCount );
    SW_REQUIRE_TRUE( firstPlainAt < listOrder.size() );
    SW_EXPECT_TRUE( lastJobAt < firstPlainAt );
}

/**
 * @brief [SceneSubsystemAccessTest] 셀 배치를 등록하는 폴리지 따라가기는 구조를 쓴다고 선언하고, 구조를 읽는 갱신(`FlushEnd`)보다 앞 단계에서 돈다
 * @details 변이: `FlushEnd` 에 읽기 전용으로 되돌리면 두 단언이 진다.
 */
SW_TEST_CASE( SceneSubsystemAccessTest, FoliageFollowerWritesStructureBeforeTheFrameJobs )
{
    const SceneSubsystemRegistration* pFound = nullptr;
    for ( const SceneSubsystemRegistration* pRegistration : SceneSubsystemRegistry::getAll() )
    {
        if ( string_view{ pRegistration->_pName } == "FoliageTerrainFollowerSubsystem" )
            pFound = pRegistration;
    }
    SW_REQUIRE_NOT_NULL( pFound );
    SW_EXPECT_TRUE( pFound->_frameStep == SceneFrameStep::ApplyPostPhysics );
    SW_EXPECT_TRUE( pFound->_updateAccess._writes.contains( SceneDataType::Structure ) );
}

SW_TEST_FILE_END()
