// DebrisBudget — 씬의 파편 바디 장부: 상한을 넘으면 씬 전체에서 작은 것 · 오래된 것부터 고르고, 주인은 자기 몫만 꺼낸다(감사 S-11).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/World/Physics/Scene/DebrisBudget.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDebrisBudget )

using namespace sw;

namespace
{
    /** @struct DebrisBudgetTestAccess @brief `DebrisBudget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebrisBudgetTestAccess
    {
        static constexpr const utf8* kGetBodyCount = "getBodyCount";

        static uint32 getBodyCount( const DebrisBudget& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetBodyCount ); }
    };
} // namespace

/**
 * @brief [DebrisBudgetTest] 씬 상한을 넘으면 어느 오브젝트가 먼저 틱하든 씬 전체에서 가장 오래된 작은 파편이 사라진다 — 예전에는 먼저 틱한 오브젝트가
 *        자기 (더 젊은) 파편을 지워 값을 치렀다. 큰 덩어리는 작은 것을 모두 고른 뒤에 고른다.
 */
SW_TEST_CASE( DebrisBudgetTest, GlobalBudgetEvictsOldestAcrossObjects )
{
    DebrisBudget        budget;
    const DebrisOwnerID oldObject   = budget.addOwner();
    const DebrisOwnerID youngObject = budget.addOwner();
    budget.addBody( oldObject, 1, false );   // 가장 오래된 작은 파편
    budget.addBody( oldObject, 2, true );    // 큰 덩어리
    budget.addBody( youngObject, 7, false ); // 더 젊은 작은 파편
    budget.addBody( youngObject, 8, false );

    budget.planRemovals( 2 );
    vector<uint32> listYoung;
    budget.takeRemovals( youngObject, listYoung ); // 젊은 쪽이 먼저 꺼내도
    vector<uint32> listOld;
    budget.takeRemovals( oldObject, listOld );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listOld.size() );
    SW_EXPECT_EQUAL( 1u, listOld[0] ); // 오래된 쪽의 작은 파편
    SW_REQUIRE_EQUAL( size_t{ 1 }, listYoung.size() );
    SW_EXPECT_EQUAL( 7u, listYoung[0] ); // 큰 덩어리(2)보다 작은 파편이 먼저다

    // 넘긴 몫은 지워질 것으로 센다 — 주인이 지우기 전에 다시 골라도 더 고르지 않는다.
    budget.planRemovals( 2 );
    listOld.clear();
    budget.takeRemovals( oldObject, listOld );
    SW_EXPECT_EQUAL( size_t{ 1 }, listOld.size() );

    budget.removeBody( oldObject, 1 );
    budget.removeBody( youngObject, 7 );
    SW_EXPECT_EQUAL( 2u, DebrisBudgetTestAccess::getBodyCount( budget ) );
    budget.planRemovals( 2 );
    listOld.clear();
    budget.takeRemovals( oldObject, listOld );
    SW_EXPECT_TRUE( listOld.empty() ); // 상한 안이다

    budget.removeOwner( oldObject );
    SW_EXPECT_EQUAL( 1u, DebrisBudgetTestAccess::getBodyCount( budget ) );
}

/**
 * @brief [DebrisBudgetTest] 장부는 (주인, 그룹) 키 순으로 하나만 든다 — 올린 차례가 키 순과 달라도 `removeBody` · `removeOwner` · `takeRemovals` 가 제 주인의 몫만 찾는다.
 */
SW_TEST_CASE( DebrisBudgetTest, LookupIgnoresInsertionOrder )
{
    DebrisBudget        budget;
    const DebrisOwnerID first  = budget.addOwner();
    const DebrisOwnerID second = budget.addOwner();
    budget.addBody( second, 5, false );
    budget.addBody( first, 9, false );
    budget.addBody( second, 1, false );
    budget.addBody( first, 3, true );

    budget.removeBody( second, 5 );
    budget.removeBody( second, 5 ); // 이미 없는 것은 아무것도 하지 않는다
    SW_EXPECT_EQUAL( 3u, DebrisBudgetTestAccess::getBodyCount( budget ) );

    budget.planRemovals( 0 );
    vector<uint32> listSecond;
    budget.takeRemovals( second, listSecond );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSecond.size() );
    SW_EXPECT_EQUAL( 1u, listSecond[0] );
    vector<uint32> listFirst;
    budget.takeRemovals( first, listFirst );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listFirst.size() );
    SW_EXPECT_EQUAL( 3u, listFirst[0] ); // 키(그룹 번호) 순으로 나온다

    budget.removeOwner( second );
    SW_EXPECT_EQUAL( 2u, DebrisBudgetTestAccess::getBodyCount( budget ) );
    budget.removeOwner( first );
    SW_EXPECT_EQUAL( 0u, DebrisBudgetTestAccess::getBodyCount( budget ) );
}

SW_TEST_FILE_END()
