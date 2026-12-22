// ArenaUnitStateTest — 아레나 유닛 몸의 상태 코덱 왕복: 디렉터가 키에 싣는 몸 바이트(`ComponentStateCodec::captureObject`)를 다시 세운 몸에 입히면
// 다음 틱이 읽는 바라보는 쪽이 저장한 몸과 같다. 인스턴스는 프리팹 대신 같은 컴포넌트를 코드로 단 오브젝트다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/PrefabPoolComponentSpawner.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

SW_TEST_FILE_BEGIN( TestArenaUnitState )

using namespace sw;

namespace
{
    constexpr const utf8* kPreviousButtonDownField = "_previousButtonDown";
} // namespace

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
    pSavedUnit->assignGameMode( GameObjectHandle{}, savedFacing );
    pRebuiltUnit->assignGameMode( GameObjectHandle{}, float3{ 0.0f, 0.0f, 1.0f } ); // 디렉터가 스폰할 때 주는 중앙 쪽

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

/**
 * @brief [ArenaUnitStateTest] 폰 버튼은 권위 월드에서만 어빌리티 입력으로 넘어간다(접속한 클라이언트의 유닛은 누른 버튼을 기억하지 않는다)
 * @details 어빌리티 카탈로그가 없어 디렉터는 판을 열지 못하지만, 유닛 틱은 디렉터 컴포넌트만 찾는다.
 */
SW_TEST_CASE( ArenaUnitStateTest, OnlyTheAuthorityWorldPressesAbilityButtons )
{
    SW_EXPECT_LOG( "ArenaGameMode.AbilityCatalogNotLoaded" );
    for ( const NetPeerRole role : { NetPeerRole::Client, NetPeerRole::Server } )
    {
        GameObjectManager       manager;
        SceneNetLinkTestBinding link( manager, role );
        GameObject* const       pDirector = manager.createGameObject( hashed_string( "Director" ) );
        GameObject* const       pUnit     = manager.createGameObject( hashed_string( "Unit" ) );
        SW_REQUIRE_TRUE( pDirector != nullptr && pUnit != nullptr );
        pDirector->addComponent<ArenaGameModeComponent>();
        pUnit->addComponent<MeshComponent>();
        pUnit->addComponent<AbilitySystemComponent>();
        PawnComponent*                  pPawn      = pUnit->addComponent<PawnComponent>();
        ArenaUnitComponent*             pArenaUnit = pUnit->addComponent<ArenaUnitComponent>();
        IntentTrackControllerComponent* pTrack     = manager.createGameObject( hashed_string( "Track" ) )->addComponent<IntentTrackControllerComponent>();
        SW_REQUIRE_TRUE( pPawn != nullptr && pArenaUnit != nullptr && pTrack != nullptr );
        pArenaUnit->assignGameMode( pDirector->getHandle(), float3{ 0.0f, 0.0f, 1.0f } );
        manager.beginPlay();

        ControlIntent press;
        press.setButton( 0, true );
        pTrack->play( *pPawn, vector<ControlIntent>( 4, press ), false );
        manager.update( GameSeconds{ 1.0f / 60.0f } );
        manager.update( GameSeconds{ 1.0f / 60.0f } );
        SW_REQUIRE_TRUE( pPawn->getIntent().isDown( 0 ) ); // 두 월드 모두 의도는 폰까지 온다
        const uint32 expected = role == NetPeerRole::Server ? 1u : 0u;
        SW_EXPECT_EQUAL( expected, test::ReflectedFieldRead::read<uint32>( *pArenaUnit, kPreviousButtonDownField ) );
        manager.endPlay();
    }
}

SW_TEST_FILE_END()
