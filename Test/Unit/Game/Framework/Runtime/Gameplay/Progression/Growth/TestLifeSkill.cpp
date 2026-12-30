#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLifeSkill )

using namespace sw;

namespace
{
    /** @struct LifeSkillComponentTestAccess @brief `LifeSkillComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LifeSkillComponentTestAccess
    {
        static constexpr const utf8* kGetTotalXP = "getTotalXP";

        static int64 getTotalXP( const LifeSkillComponent& self, LifeSkillType type ) { return test::ReflectedMethod<int64( LifeSkillType )>::call( self, kGetTotalXP, type ); }

        static optional<int32> findLevel( const LifeSkillComponent& self, const hashed_string& skill )
        {
            const optional<LifeSkillType> type = EnumNameCache::tryParseEnum<LifeSkillType>( skill.c_str() );
            if ( type.has_value() == false )
                return nullopt;
            return self.getLevel( *type );
        }
    };
} // namespace

/** @brief [LifeSkillTest] 행동 세 번(30 경험치)에 2 레벨이 되고, 기운은 모자라면 쓰지 않으며 게임 시간만큼 찬다 */
SW_TEST_CASE( LifeSkillTest, ExperienceLevelsAndEnergy )
{
    GameObjectManager         manager;
    LifeSkillComponent* const pLife = manager.createGameObject( hashed_string( "Player" ) )->addComponent<LifeSkillComponent>();
    SW_REQUIRE_TRUE( pLife != nullptr );

    SW_EXPECT_EQUAL( 0, pLife->gain( LifeSkillType::Gathering, 20 ) );
    SW_EXPECT_EQUAL( 1, pLife->gain( LifeSkillType::Gathering, 10 ) );
    SW_EXPECT_EQUAL( 2, pLife->getLevel( LifeSkillType::Gathering ) );
    SW_EXPECT_EQUAL( 0, pLife->getYieldBonus( LifeSkillType::Gathering ) );
    SW_EXPECT_TRUE( pLife->gain( LifeSkillType::Hunting, 100000 ) >= 10 );
    SW_EXPECT_TRUE( pLife->getYieldBonus( LifeSkillType::Hunting ) >= 1 );
    SW_EXPECT_EQUAL( 1, pLife->getLevel( LifeSkillType::Fishing ) );
    SW_EXPECT_TRUE( LifeSkillComponentTestAccess::findLevel( *pLife, hashed_string( "Gathering" ) ) == optional<int32>{ 2 } );
    SW_EXPECT_FALSE( LifeSkillComponentTestAccess::findLevel( *pLife, hashed_string( "Sailing" ) ).has_value() );

    SW_EXPECT_FALSE( pLife->trySpendEnergy( 101 ) );
    SW_EXPECT_TRUE( pLife->trySpendEnergy( 40 ) );
    SW_EXPECT_EQUAL( 60, pLife->getEnergy() );
    pLife->recoverEnergy( 2 );
    SW_EXPECT_EQUAL( 70, pLife->getEnergy() );
    pLife->recoverEnergy( 1000 );
    SW_EXPECT_EQUAL( 100, pLife->getEnergy() );
}

/** @brief [LifeSkillTest] 경험치와 쓴 기운은 상태 코덱을 거쳐 다른 오브젝트에 그대로 옮는다 */
SW_TEST_CASE( LifeSkillTest, StateRoundTrip )
{
    GameObjectManager         manager;
    GameObject* const         pSource = manager.createGameObject( hashed_string( "Source" ) );
    GameObject* const         pTarget = manager.createGameObject( hashed_string( "Target" ) );
    LifeSkillComponent* const pFrom   = pSource->addComponent<LifeSkillComponent>();
    LifeSkillComponent* const pTo     = pTarget->addComponent<LifeSkillComponent>();
    SW_REQUIRE_TRUE( pFrom != nullptr && pTo != nullptr );
    (void)pFrom->gain( LifeSkillType::Trading, 45 );
    SW_REQUIRE_TRUE( pFrom->trySpendEnergy( 25 ) );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pSource, bytes ) );
    ComponentStateCodec::restoreObject( *pTarget, bytes );
    SW_EXPECT_EQUAL( 45, LifeSkillComponentTestAccess::getTotalXP( *pTo, LifeSkillType::Trading ) );
    SW_EXPECT_EQUAL( 75, pTo->getEnergy() );
}

SW_TEST_FILE_END()
