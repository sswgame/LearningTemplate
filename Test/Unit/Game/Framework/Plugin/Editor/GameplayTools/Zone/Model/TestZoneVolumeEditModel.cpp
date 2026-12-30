// ZoneVolumeEditModelTest — 지역 볼륨 인스펙터의 줄: 출처, 차례, 이 자리가 적은 매개변수와 되돌리기, 고칠 수 없는 항목(nogpu).
#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Zone/Model/ZoneVolumeEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestZoneVolumeEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    ZoneBehaviorDef makeBehavior( const utf8* pName, ZoneOverrideOp op, const vector<ZoneParamDef>& listParam )
    {
        ZoneBehaviorDef behavior;
        behavior._name      = hashed_string( pName );
        behavior._type      = hashed_string( "PhysicsField" );
        behavior._op        = op;
        behavior._listParam = listParam;
        return behavior;
    }
} // namespace

/** @brief [ZoneVolumeEditModelTest] 덮어쓰기와 프리셋 유무가 출처를 정하고, 뺀 모듈은 제자리에, 더한 모듈은 끝에 선다 */
SW_TEST_CASE( ZoneVolumeEditModelTest, OverrideAndPresetDecideTheOriginAndOrder )
{
    const ZoneParamDef            speed{ hashed_string( "speed" ), "1" };
    const vector<ZoneBehaviorDef> listPreset{ makeBehavior( "sink", ZoneOverrideOp::Merge, { speed } ), makeBehavior( "heat", ZoneOverrideOp::Merge, { speed } ),
                                              makeBehavior( "fog", ZoneOverrideOp::Merge, { speed } ), makeBehavior( "pull", ZoneOverrideOp::Merge, { speed } ) };
    const vector<ZoneBehaviorDef> listOverride{ makeBehavior( "poison", ZoneOverrideOp::Merge, { speed } ), makeBehavior( "heat", ZoneOverrideOp::Merge, {} ),
                                                makeBehavior( "fog", ZoneOverrideOp::Replace, { speed } ), makeBehavior( "pull", ZoneOverrideOp::Remove, {} ) };
    const vector<ZoneBehaviorDef> listMerged{ listPreset[0], listPreset[1], listOverride[2], listOverride[0] };

    vector<ZoneVolumeEditModel::BehaviorRow> listRow;
    ZoneVolumeEditModel::populateRows( listPreset, listMerged, listOverride, listRow );
    SW_REQUIRE_EQUAL( size_t( 5 ), listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._name == hashed_string( "sink" ) && listRow[0]._origin == ZoneBehaviorOrigin::Inherited );
    SW_EXPECT_TRUE( listRow[1]._name == hashed_string( "heat" ) && listRow[1]._origin == ZoneBehaviorOrigin::Changed );
    SW_EXPECT_TRUE( listRow[2]._name == hashed_string( "fog" ) && listRow[2]._origin == ZoneBehaviorOrigin::Replaced );
    SW_EXPECT_TRUE( listRow[3]._name == hashed_string( "pull" ) && listRow[3]._origin == ZoneBehaviorOrigin::Removed );
    SW_EXPECT_TRUE( listRow[4]._name == hashed_string( "poison" ) && listRow[4]._origin == ZoneBehaviorOrigin::Added );

    SW_EXPECT_TRUE( listRow[0]._bParamEditable && listRow[1]._bParamEditable && listRow[4]._bParamEditable );
    SW_EXPECT_FALSE( listRow[2]._bParamEditable || listRow[3]._bParamEditable ); // 통째로 바꾸기 · 빼기는 반사 칸에서 고친다
    SW_EXPECT_TRUE( listRow[3]._listParam.empty() && listRow[3]._type.empty() ); // 합친 결과에 없다
}

/** @brief [ZoneVolumeEditModelTest] 이 자리가 적은 매개변수만 표시하고, 물려받을 값이 있는 모듈에서만 그 값을 되돌릴 수 있다 */
SW_TEST_CASE( ZoneVolumeEditModelTest, OwnParamsAreRevertableOnlyWhenInherited )
{
    const ZoneParamDef            speed{ hashed_string( "speed" ), "1" };
    const ZoneParamDef            depth{ hashed_string( "depth" ), "2" };
    const ZoneParamDef            ownDepth{ hashed_string( "depth" ), "5" };
    const vector<ZoneBehaviorDef> listPreset{ makeBehavior( "sink", ZoneOverrideOp::Merge, { speed, depth } ) };
    const vector<ZoneBehaviorDef> listOverride{ makeBehavior( "sink", ZoneOverrideOp::Merge, { ownDepth } ), makeBehavior( "poison", ZoneOverrideOp::Merge, { speed } ) };
    const vector<ZoneBehaviorDef> listMerged{ makeBehavior( "sink", ZoneOverrideOp::Merge, { speed, ownDepth } ), listOverride[1] };

    vector<ZoneVolumeEditModel::BehaviorRow> listRow;
    ZoneVolumeEditModel::populateRows( listPreset, listMerged, listOverride, listRow );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRow.size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRow[0]._listParam.size() );
    SW_EXPECT_FALSE( listRow[0]._listParam[0]._bOwn || listRow[0]._listParam[0]._bRevertable );
    SW_EXPECT_TRUE( listRow[0]._listParam[1]._bOwn && listRow[0]._listParam[1]._bRevertable );
    SW_EXPECT_TRUE( listRow[0]._listParam[1]._value == "5" );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRow[1]._listParam.size() );
    SW_EXPECT_TRUE( listRow[1]._listParam[0]._bOwn );
    SW_EXPECT_FALSE( listRow[1]._listParam[0]._bRevertable ); // 더한 모듈은 모듈째 되돌린다
}

SW_TEST_FILE_END()
