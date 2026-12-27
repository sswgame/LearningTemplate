// ArenaUnitStateTest — 아레나 유닛 몸의 상태 코덱 왕복: 디렉터가 키에 싣는 몸 바이트(`ComponentStateCodec::captureObject`)를 다시 세운 몸에 입히면
// 다음 틱이 읽는 바라보는 쪽이 저장한 몸과 같다. 인스턴스는 프리팹 대신 같은 컴포넌트를 코드로 단 오브젝트다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/PrefabPoolComponentSpawner.h"

SW_TEST_FILE_BEGIN( TestArenaUnitState )

using namespace sw;

/** @brief [ArenaUnitStateTest] 몸 바이트를 다시 세운 몸에 입히면 바라보는 쪽이 저장한 몸과 같다(유닛 컴포넌트 코덱이 올라 있다) */
SW_TEST_CASE( ArenaUnitStateTest, RestoredBodyFacesTheSavedWay )
{
    GameObjectManager manager;
    PrefabPool        bodyPool = PrefabPoolComponentSpawner<MeshComponent, AbilitySystemComponent, PawnComponent, ArenaUnitComponent>::makePool( 4 );
    GameObject*       pSaved   = bodyPool.acquire( manager, "ArenaGrunt" );
    GameObject*       pRebuilt = bodyPool.acquire( manager, "ArenaGrunt" );
    SW_REQUIRE_TRUE( pSaved != nullptr && pRebuilt != nullptr && pSaved != pRebuilt );
    ArenaUnitComponent* pSavedUnit   = pSaved->getComponent<ArenaUnitComponent>();
    ArenaUnitComponent* pRebuiltUnit = pRebuilt->getComponent<ArenaUnitComponent>();
    SW_REQUIRE_TRUE( pSavedUnit != nullptr && pRebuiltUnit != nullptr );

    const float3 savedFacing{ 0.6f, 0.0f, -0.8f };
    pSavedUnit->initializeUnit( GameObjectHandle{}, savedFacing );
    pRebuiltUnit->initializeUnit( GameObjectHandle{}, float3{ 0.0f, 0.0f, 1.0f } ); // 디렉터가 스폰할 때 주는 중앙 쪽

    vector<uint8> bodyBytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pSaved, bodyBytes ) );
    SW_REQUIRE_TRUE( bodyBytes.empty() == false );
    ComponentStateCodec::restoreObject( *pRebuilt, bodyBytes );

    SW_EXPECT_EQUAL( savedFacing._x, pRebuiltUnit->getFacing()._x );
    SW_EXPECT_EQUAL( savedFacing._z, pRebuiltUnit->getFacing()._z );
    SW_EXPECT_EQUAL( 1.0f, pRebuiltUnit->getDeathRemainRatio() );
    // 쓰러진 몸은 틱이 회전을 다시 적지 않으므로 상태를 입힐 때 모델이 읽은 쪽을 봐야 한다
    const MeshComponent* pRebuiltMesh = pRebuilt->getComponent<MeshComponent>();
    SW_REQUIRE_TRUE( pRebuiltMesh != nullptr );
    SW_EXPECT_EQUAL( MathUtil::atan2( savedFacing._x, savedFacing._z ), pRebuiltMesh->getLocalRotation()._y );
}

SW_TEST_FILE_END()
