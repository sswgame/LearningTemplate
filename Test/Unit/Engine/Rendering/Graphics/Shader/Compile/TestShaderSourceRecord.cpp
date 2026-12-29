#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceRecord.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestShaderSourceRecord )

using namespace sw;

namespace
{
    /** @struct ShaderSourceRecordTestAccess @brief `ShaderSourceRecord` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderSourceRecordTestAccess
    {
        static constexpr const utf8* kMapEntryField = "_mapEntry";

        static size_t getEntryCount( const ShaderSourceRecord& self ) { return test::ReflectedFieldRead::readReference<unordered_map<uint64, ShaderSourceRecord::Entry>>( self, kMapEntryField ).size(); }
    };
} // namespace

/**
 * @brief [ShaderSourceRecordTest] 쓰고 읽은 기록이 동작마다 같은 입력 목록 · 해시를 주고, 같은 입력 목록은 한 번만 든다
 */
SW_TEST_CASE( ShaderSourceRecordTest, RoundTripSharesEqualInputLists )
{
    CookInput header;
    header._source      = "engine/shaders/common/common.hlsli";
    header._contentHash = 7;
    CookInput missing;
    missing._type   = CookInputType::DiskFile;
    missing._source = "D:/x/none.hlsli";

    ShaderSourceRecord record;
    record.add( 10, 100, { header, missing } );
    record.add( 11, 101, { header, missing } );
    record.add( 12, 100, { header } );
    vector<uint8> bytes;
    record.write( bytes );

    ShaderSourceRecord loaded;
    SW_REQUIRE_TRUE( loaded.read( bytes ) );
    SW_EXPECT_EQUAL( size_t( 3 ), ShaderSourceRecordTestAccess::getEntryCount( loaded ) );
    SW_EXPECT_EQUAL( size_t( 2 ), loaded.getInputLists().size() );
    SW_REQUIRE_TRUE( loaded.find( 11 ) != nullptr );
    SW_EXPECT_EQUAL( uint64( 101 ), loaded.find( 11 )->_bytecodeHash );
    const vector<CookInput> listExpected{ header, missing };
    SW_EXPECT_TRUE( loaded.getInputLists()[loaded.find( 11 )->_inputListIndex] == listExpected );
    SW_EXPECT_TRUE( loaded.find( 13 ) == nullptr );

    // 읽은 기록에 같은 입력 목록을 더해도 목록이 늘지 않는다
    loaded.add( 20, 200, listExpected );
    SW_EXPECT_EQUAL( size_t( 2 ), loaded.getInputLists().size() );
    SW_EXPECT_EQUAL( loaded.find( 11 )->_inputListIndex, loaded.find( 20 )->_inputListIndex );

    bytes.pop_back();
    SW_EXPECT_FALSE( loaded.read( bytes ) );
}

/** @brief [ShaderSourceRecordTest] 해시 0 인 입력과 찾지 못한 입력(해시 없음)은 쓰고 읽어도 다른 입력이다 */
SW_TEST_CASE( ShaderSourceRecordTest, ZeroHashIsNotMissing )
{
    CookInput missing;
    missing._type   = CookInputType::DiskFile;
    missing._source = "D:/x/none.hlsli";
    CookInput zero  = missing;
    zero._contentHash = uint64( 0 );

    ShaderSourceRecord record;
    record.add( 1, 100, { missing } );
    record.add( 2, 200, { zero } );
    vector<uint8> bytes;
    record.write( bytes );

    ShaderSourceRecord loaded;
    SW_REQUIRE_TRUE( loaded.read( bytes ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), loaded.getInputLists().size() );
    SW_REQUIRE_TRUE( loaded.find( 1 ) != nullptr && loaded.find( 2 ) != nullptr );
    const vector<CookInput>& listMissing = loaded.getInputLists()[loaded.find( 1 )->_inputListIndex];
    const vector<CookInput>& listZero    = loaded.getInputLists()[loaded.find( 2 )->_inputListIndex];
    SW_REQUIRE_EQUAL( size_t( 1 ), listMissing.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listZero.size() );
    SW_EXPECT_FALSE( listMissing[0]._contentHash.has_value() );
    SW_EXPECT_TRUE( listZero[0]._contentHash == uint64( 0 ) );
}

/** @brief [ShaderSourceRecordTest] 머리(`FormatDesc` 표 · 판)가 틀린 바이트는 본문이 맞아도 읽지 않는다 */
SW_TEST_CASE( ShaderSourceRecordTest, WrongHeadIsRefused )
{
    ShaderSourceRecord record;
    record.add( 1, 100, {} );
    vector<uint8> bytes;
    record.write( bytes );
    ShaderSourceRecord loaded;
    SW_REQUIRE_TRUE( loaded.read( bytes ) );

    vector<uint8> otherTag = bytes;
    otherTag[0] ^= 0xFFu;
    SW_EXPECT_FALSE( loaded.read( otherTag ) );
    SW_EXPECT_EQUAL( size_t( 1 ), ShaderSourceRecordTestAccess::getEntryCount( loaded ) ); // 진 읽기는 앞에서 읽은 기록을 그대로 둔다(`StagedRead`)
    SW_EXPECT_TRUE( loaded.find( 1 ) != nullptr );

    vector<uint8> newerVersion = bytes;
    newerVersion[sizeof( uint32 )] += 1; // 판 칸의 낮은 바이트(리틀 엔디언)
    SW_EXPECT_FALSE( loaded.read( newerVersion ) );
}

/** @brief [ShaderSourceRecordTest] 있던 기록에서 입력이 지금도 맞는 항목만 이어받고, 서술은 소스 · 형식 · 도구 · 소스 내용이 하나라도 다르면 다르다 */
SW_TEST_CASE( ShaderSourceRecordTest, FreshEntriesCarryOver )
{
    CookInput header;
    header._source = "engine/shaders/common/common.hlsli";
    CookInput other;
    other._source = "engine/shaders/other.hlsli";
    ShaderSourceRecord old;
    old.add( 1, 100, { header } );
    old.add( 2, 200, { other } );
    ShaderSourceRecord record;
    record.addFresh( old, { 1, 0 } );
    record.add( 3, 300, { header } );
    SW_EXPECT_EQUAL( size_t( 2 ), ShaderSourceRecordTestAccess::getEntryCount( record ) );
    SW_EXPECT_EQUAL( size_t( 1 ), record.getInputLists().size() );
    SW_EXPECT_TRUE( record.find( 1 ) != nullptr && record.find( 2 ) == nullptr && record.find( 3 ) != nullptr );

    const string description = ShaderSourceRecord::makeKeyDescription( "engine/shaders/a.hlsl", "dx12", 1, 2 );
    SW_EXPECT_TRUE( description != ShaderSourceRecord::makeKeyDescription( "engine/shaders/b.hlsl", "dx12", 1, 2 ) );
    SW_EXPECT_TRUE( description != ShaderSourceRecord::makeKeyDescription( "engine/shaders/a.hlsl", "vulkan", 1, 2 ) );
    SW_EXPECT_TRUE( description != ShaderSourceRecord::makeKeyDescription( "engine/shaders/a.hlsl", "dx12", 3, 2 ) );
    SW_EXPECT_TRUE( description != ShaderSourceRecord::makeKeyDescription( "engine/shaders/a.hlsl", "dx12", 1, 3 ) );
}

SW_TEST_FILE_END()
