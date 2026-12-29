// RTSUnitViewPoolResetTest — 죽음 · 안개로 빠진 유닛 뷰를 풀(`PrefabPool`)에 돌려주면 다시 꺼낸 뷰가 갓 스폰한 뷰와 같다(따라가는 유닛 없음 · 자리 맞추기 전 · 메시 숨김).
// 인스턴스는 프리팹 대신 같은 컴포넌트를 코드로 단 오브젝트다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSUnitViewComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/PrefabPoolComponentSpawner.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRTSUnitViewPoolReset )

using namespace sw;

namespace
{
    /** @struct RTSUnitViewComponentTestAccess @brief `RTSUnitViewComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RTSUnitViewComponentTestAccess
    {
        static constexpr const utf8* kMeasureViewLag = "measureViewLag";

        static float32 measureViewLag( const RTSUnitViewComponent& self ) { return test::ReflectedMethod<float32()>::call( self, kMeasureViewLag ); }
    };

    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kPlacedField = "_bPlaced";
} // namespace

/** @brief [RTSUnitViewPoolResetTest] 유닛을 따라가던 뷰를 돌려주고 다시 꺼내면 같은 오브젝트가 배정 전 뷰다 */
SW_TEST_CASE( RTSUnitViewPoolResetTest, ReleasedViewComesBackUnassigned )
{
    GameObjectManager manager;
    PrefabPool        pool    = PrefabPoolComponentSpawner<MeshComponent, RTSUnitViewComponent>::makePool( 4 );
    GameObject*       pObject = pool.acquire( manager, "RTSUnit" );
    SW_REQUIRE_NOT_NULL( pObject ); // 처음 만든 인스턴스로 풀 계약을 확인했다
    RTSUnitViewComponent* pView = pObject->getComponent<RTSUnitViewComponent>();
    SW_REQUIRE_NOT_NULL( pView );
    const RTSUnitID freshUnit = pView->getUnitID();

    pView->assignUnit( GameObjectHandle{}, RTSUnitID::make( 3, 1 ), 2.0f );
    SW_REQUIRE_TRUE( pView->getUnitID().isValid() );

    pool.release( manager, pObject->getHandle() );
    SW_REQUIRE_TRUE( pool.acquire( manager, "RTSUnit" ) == pObject );
    SW_EXPECT_EQUAL( freshUnit.isValid(), pView->getUnitID().isValid() );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pView, kPlacedField ) );
    SW_EXPECT_NEAR( -1.0f, RTSUnitViewComponentTestAccess::measureViewLag( *pView ), 1.0e-6f );
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getCreatedCount().get() );
}

SW_TEST_FILE_END()
