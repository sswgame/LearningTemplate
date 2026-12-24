#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/ArenaDashAbility.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestArenaAimPreview )

using namespace sw;

/** @brief [ArenaAimPreviewTest] `range` 가 있는 어빌리티는 그 반지름 원이고, 모양 근거가 없거나 탄 정의를 못 찾으면 그릴 것이 없다 */
SW_TEST_CASE( ArenaAimPreviewTest, ShapeComesFromAbilityData )
{
    ArenaMeleeStrikeAbility ability;
    AreaShape               shape{};
    SW_EXPECT_FALSE( ArenaUnitComponent::tryMakeAimShape( ability, nullptr, shape ) );

    ability.getDef()._mapParameter[hashed_string( "range" )] = 2.2f;
    SW_REQUIRE_TRUE( ArenaUnitComponent::tryMakeAimShape( ability, nullptr, shape ) );
    SW_EXPECT_TRUE( shape._kind == AreaShapeKind::Circle );
    SW_EXPECT_NEAR( 2.2f, shape._radius, 1.0e-5f );

    ability.getDef()._mapNameParameter[hashed_string( "projectile" )] = hashed_string( "arena_fireball" );
    SW_EXPECT_FALSE( ArenaUnitComponent::tryMakeAimShape( ability, nullptr, shape ) );
}

SW_TEST_FILE_END()
