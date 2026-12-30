// NetEmulationPresetTable — 엔진 팩의 회선 프리셋 표를 읽어 이름(대소문자 무시)으로 조건을 만들고(ms → 초, % → 비율, KB/s → B/s), 틀린 표는 로드 때 거절한다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Engine/System/Config/Network/NetEmulationPresetTable.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Compose/ReflectedXMLAssetTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetEmulationPresetTable )

using namespace sw;

namespace
{
    /** @struct NetEmulationPresetTableTestAccess @brief `NetEmulationPresetTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetEmulationPresetTableTestAccess
    {
        static constexpr const utf8* kFindPreset = "findPreset";

        static const NetEmulationPresetDef* findPreset( const NetEmulationPresetTable& self, string_view name ) { return test::ReflectedMethod<const NetEmulationPresetDef*( string_view )>::call( self, kFindPreset, name ); }
    };
} // namespace

/**
 * @brief [NetEmulationPresetTableTest] 엔진 팩의 회선 프리셋 표를 읽고 이름(대소문자 무시)으로 조건을 만든다 — 꺼짐은 조건이 꺼져 있고, 끊김은 전부 잃는다
 * @details 값의 기준은 데이터(`net_emulation.presets.xml`)다. 여기서는 단위 변환(ms → 초, % → 비율, KB/s → B/s)과 조회만 본다.
 */
SW_TEST_CASE( NetEmulationPresetTableTest, ShippedTableMakesConditionsByName )
{
    NetEmulationPresetTable table;
    SW_REQUIRE_TRUE( table.loadFromAsset( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._netEmulationPresets.get() } ) );
    SW_REQUIRE_TRUE( table._listPreset.empty() == false );

    const NetEmulationPresetDef* pLTE = NetEmulationPresetTableTestAccess::findPreset( table, "LTE" );
    SW_REQUIRE_NOT_NULL( pLTE );
    NetEmulationConditions conditions;
    SW_REQUIRE_TRUE( table.tryGetConditions( "lte", conditions ) );
    SW_EXPECT_NEAR( pLTE->_latency.toSeconds(), conditions._latency.toSeconds(), 1.0e-9 );
    SW_EXPECT_NEAR( pLTE->_lossPercent / 100.0f, conditions._lossRate, 1.0e-6 );
    SW_EXPECT_EQUAL( pLTE->_bandwidthKilobytesPerSecond * static_cast<int32>( constant::memory::kBytesPerKilobyte ), conditions._bandwidthBytesPerSecond );

    SW_REQUIRE_TRUE( table.tryGetConditions( "off", conditions ) );
    SW_EXPECT_FALSE( conditions.isActive() );
    SW_REQUIRE_TRUE( table.tryGetConditions( "disconnected", conditions ) );
    SW_EXPECT_NEAR( 1.0f, conditions._lossRate, 1.0e-6 );
    SW_EXPECT_FALSE( table.tryGetConditions( "dialup", conditions ) );
    SW_EXPECT_TRUE( table.makePresetNames().find( "badwifi" ) != string::npos );

    // 이름은 쉼표 · 공백 하나로 잇고 앞뒤에 구분자가 남지 않는다.
    NetEmulationPresetTable pair;
    pair._listPreset.resize( 2 );
    pair._listPreset[0]._name = "off";
    pair._listPreset[1]._name = "lte";
    SW_EXPECT_EQUAL( string( "off, lte" ), pair.makePresetNames() );
}

namespace
{
    struct BrokenPresetTable
    {
        const utf8* _pXML;
        const utf8* _pExpectedID;
    };

    const BrokenPresetTable kArrBrokenPresetTable[] = {
        {                                   "<NetEmulationPresetTable><_listPreset><NetEmulationPresetDef _name=\"a\" _label=\"A\" _pingMs=\"5\"/></_listPreset></NetEmulationPresetTable>",
         "Serialization.OrphanValue"                                                                                                                                                                                        },
        {                            "<NetEmulationPresetTable><_listPreset><NetEmulationPresetDef _name=\"a\" _label=\"A\" _lossPercent=\"150\"/></_listPreset></NetEmulationPresetTable>",
         "Serialization.ValueOutOfRange"                                                                                                                                                                                    },
        {"<NetEmulationPresetTable><_listPreset><NetEmulationPresetDef _name=\"a\" _label=\"A\"/><NetEmulationPresetDef _name=\"A\" _label=\"B\"/></_listPreset></NetEmulationPresetTable>",
         "Net.PresetDuplicate"                                                                                                                                                                                              },
        {                                                                                                  "<NetEmulationPresetTable><_listPreset></_listPreset></NetEmulationPresetTable>",          "Net.PresetTableEmpty"},
        // 대역폭 × 1024 가 int32 를 넘는 값(2,097,152 KB/s 부터) · 연결 시한을 넘는 지연은 범위 밖이다
        {        "<NetEmulationPresetTable><_listPreset><NetEmulationPresetDef _name=\"a\" _label=\"A\" _bandwidthKilobytesPerSecond=\"2097152\"/></_listPreset></NetEmulationPresetTable>",
         "Serialization.ValueOutOfRange"                                                                                                                                                                                    },
        {                              "<NetEmulationPresetTable><_listPreset><NetEmulationPresetDef _name=\"a\" _label=\"A\" _latency=\"60000\"/></_listPreset></NetEmulationPresetTable>", "Serialization.ValueOutOfRange"},
    };
} // namespace

/**
 * @brief [NetEmulationPresetTableTest] 틀린 표는 로드 시점에 오류다 — 모르는 속성, 범위 밖 값, 겹친 이름, 빈 표. 실패하면 표가 비어 코드 폴백이 없다
 */
SW_TEST_CASE_EACH( NetEmulationPresetTableTest, BrokenTableIsRejectedAtLoad, kArrBrokenPresetTable )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "broken.presets.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, param._pXML ).has_value() );
    SW_EXPECT_LOG( param._pExpectedID );
    NetEmulationPresetTable table;
    SW_EXPECT_FALSE_MSG( ReflectedXMLAssetTestAccess::loadFromFile( table, path ), param._pXML );
    SW_EXPECT_TRUE( table._listPreset.empty() );
}

SW_TEST_FILE_END()
