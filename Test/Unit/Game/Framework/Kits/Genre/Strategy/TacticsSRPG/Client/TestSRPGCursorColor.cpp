// SRPGCursorColorTest — 전장의 유닛 색: 제3세력은 적과 다른 색이다(양쪽 모두와 싸운다). 키트 Game_Client_TacticsSRPG(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Math/Color.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGCursorComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSRPGCursorColor )

using namespace sw;

namespace
{
    // 칸 · 함수 이름은 여기 한 곳에만 적는다(이름이 바뀌면 반사 도우미가 치명 오류로 멈춘다).
    constexpr const utf8* kPlayerColorField   = "_playerColor";
    constexpr const utf8* kSelectedColorField = "_selectedColor";
    constexpr const utf8* kEnemyColorField    = "_enemyColor";
    constexpr const utf8* kThirdColorField    = "_thirdColor";
    constexpr const utf8* kFindUnitColor      = "findUnitColor";
} // namespace

/** @brief [SRPGCursorColorTest] 아군 · 고른 아군 · 적 · 제3세력이 저마다 제 색이다 */
SW_TEST_CASE( SRPGCursorColorTest, ThirdFactionHasItsOwnColor )
{
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SRPGGameModeComponent>() );
    SRPGCursorComponent* const pCursor = pObject->addComponent<SRPGCursorComponent>();
    SW_REQUIRE_NOT_NULL( pCursor );

    const SRGBColor player{ 0.0f, 0.0f, 1.0f, 1.0f };
    const SRGBColor selected{ 0.0f, 1.0f, 1.0f, 1.0f };
    const SRGBColor enemy{ 1.0f, 0.0f, 0.0f, 1.0f };
    const SRGBColor third{ 1.0f, 1.0f, 0.0f, 1.0f };
    test::ReflectedFieldRead::write( *pCursor, kPlayerColorField, player );
    test::ReflectedFieldRead::write( *pCursor, kSelectedColorField, selected );
    test::ReflectedFieldRead::write( *pCursor, kEnemyColorField, enemy );
    test::ReflectedFieldRead::write( *pCursor, kThirdColorField, third );

    using FindUnitColor = test::ReflectedMethod<SRGBColor( int32, bool )>;
    SW_EXPECT_TRUE( FindUnitColor::call( *pCursor, kFindUnitColor, kSRPGPlayerTeam, false ) == player );
    SW_EXPECT_TRUE( FindUnitColor::call( *pCursor, kFindUnitColor, kSRPGPlayerTeam, true ) == selected );
    SW_EXPECT_TRUE( FindUnitColor::call( *pCursor, kFindUnitColor, kSRPGEnemyTeam, true ) == enemy );
    SW_EXPECT_TRUE( FindUnitColor::call( *pCursor, kFindUnitColor, kSRPGThirdTeam, false ) == third );
}

SW_TEST_FILE_END()
