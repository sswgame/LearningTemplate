// ZoneBehaviorOriginTest — 지역 볼륨 모듈 줄의 출처: 덮어쓰기가 없으면 물려받음, 프리셋에 없으면 더함, 있으면 방식대로(nogpu).
#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Zone/ZoneBehaviorOrigin.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestZoneBehaviorOrigin )

using namespace sw;
using namespace sw::editor;

/** @brief [ZoneBehaviorOriginTest] 덮어쓰기와 프리셋 유무가 출처를 정한다 */
SW_TEST_CASE( ZoneBehaviorOriginTest, OverrideAndPresetDecideTheOrigin )
{
    vector<ZoneBehaviorDef> listOverride( 2 );
    listOverride[0]._name = hashed_string( "heat" );
    listOverride[0]._op   = ZoneOverrideOp::Merge;
    listOverride[1]._name = hashed_string( "fog" );
    listOverride[1]._op   = ZoneOverrideOp::Replace;

    const ZoneBehaviorDef* pHeat = &listOverride[0];
    const ZoneBehaviorDef* pFog  = &listOverride[1];

    SW_EXPECT_TRUE( ZoneBehaviorOriginClassifier::classify( nullptr, true ) == ZoneBehaviorOrigin::Inherited );
    SW_EXPECT_TRUE( ZoneBehaviorOriginClassifier::classify( pHeat, true ) == ZoneBehaviorOrigin::Changed );
    SW_EXPECT_TRUE( ZoneBehaviorOriginClassifier::classify( pFog, true ) == ZoneBehaviorOrigin::Replaced );
    SW_EXPECT_TRUE( ZoneBehaviorOriginClassifier::classify( pFog, false ) == ZoneBehaviorOrigin::Added );
    listOverride[1]._op = ZoneOverrideOp::Remove;
    SW_EXPECT_TRUE( ZoneBehaviorOriginClassifier::classify( pFog, true ) == ZoneBehaviorOrigin::Removed );
}

SW_TEST_FILE_END()
