// RTSCostCatalogTest — 유닛 값 목록(`cost`)의 읽기 검사.
#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h"

SW_TEST_FILE_BEGIN( TestRTSCostCatalog )

using namespace sw;

/** @brief [RTSCostCatalogTest] 값 목록에 같은 자원을 두 번 적은 유닛은 읽기 실패다(줄마다 보는 값 검사를 지나 앞 줄만 치르게 된다) */
SW_TEST_CASE( RTSCostCatalogTest, RefusesRepeatedCostResource )
{
    RTSCatalog valid;
    SW_EXPECT_TRUE( test::RTSTestWorld::loadUnits( valid, R"(
  <Unit id="command_center" name="command_center" kind="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10" cost="Minerals:400"/>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7" cost="Minerals:50,Gas:60"/>)" ) );

    RTSCatalog repeated;
    SW_EXPECT_LOG( "RTSCatalog.CostRepeated" );
    SW_EXPECT_FALSE( test::RTSTestWorld::loadUnits( repeated, R"(
  <Unit id="command_center" name="command_center" kind="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10" cost="Minerals:400"/>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7" cost="Minerals:50,Minerals:60"/>)" ) );
}

SW_TEST_FILE_END()
