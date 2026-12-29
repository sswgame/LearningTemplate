// 값 형식 함수 표(`ReflectValueOpsOf<T>`) — 이진 바이트 · 저장 글 · 사람용 글 · 상태 해시가 형식의 멤버로 가고, 표를 든 형식 정보는 구조체로 세지 않는지.
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/ReflectValueOps.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestReflectValueOps )

using namespace sw;

namespace
{
    /** @brief 해시 함수까지 낸 값 형식입니다. 저장 글과 사람용 글이 달라 표의 두 칸이 바뀌면 드러난다. */
    struct HashedValueTestState
    {
        int32 _number{ 0 };

        string toText() const { return to_string( _number ); }
        bool   assign( const string_view text ) { return StringUtil::parseInt( text, _number ); }
        string toString() const
        {
            string text = "#";
            text += to_string( _number );
            return text;
        }
        void   hashState( Hasher& inoutHasher, const StateHashContextBase& ) const { inoutHasher.add( static_cast<uint8>( _number ) ); }
    };

    /** @brief 해시 함수를 내지 않은 값 형식입니다. */
    struct UnhashedValueTestState
    {
        int32 _number{ 0 };

        string toText() const { return string(); }
        bool   assign( const string_view ) { return false; }
        string toString() const { return string(); }
    };
} // namespace

/**
 * @brief [ReflectValueOpsTest] 이진은 메모리 바이트를 뒤에 붙이고, 읽은 만큼만 오프셋을 옮기며, 모자라면 값과 오프셋을 그대로 둔다
 */
SW_TEST_CASE( ReflectValueOpsTest, BinaryAppendsAndReadsExactBytes )
{
    const ReflectValueOps& ops = ReflectValueOpsOf<HashedValueTestState>::kOps;
    const HashedValueTestState    value{ 0x01020304 };
    vector<uint8>          bytes{ 0xAA };
    ops._pWriteBinary( &value, bytes );
    const vector<uint8> expectedBytes{ 0xAA, 0x04, 0x03, 0x02, 0x01 };
    SW_REQUIRE_TRUE( bytes == expectedBytes );

    HashedValueTestState readBack{};
    size_t        offset{ 1 };
    SW_EXPECT_TRUE( ops._pReadBinary( &readBack, bytes.data(), bytes.size(), offset ) );
    SW_EXPECT_EQUAL( bytes.size(), offset );
    SW_EXPECT_EQUAL( value._number, readBack._number );

    for ( const size_t badOffset : { size_t{ 2 }, bytes.size(), bytes.size() + 1 } )
    {
        offset = badOffset;
        SW_EXPECT_FALSE( ops._pReadBinary( &readBack, bytes.data(), bytes.size(), offset ) );
        SW_EXPECT_EQUAL( badOffset, offset );
        SW_EXPECT_EQUAL( value._number, readBack._number );
    }
}

/**
 * @brief [ReflectValueOpsTest] 저장 글 · 읽기 · 사람용 글 · 상태 해시는 형식의 멤버로 간다. 해시 함수가 없는 형식은 그 칸이 비어 있다
 */
SW_TEST_CASE( ReflectValueOpsTest, TextAndHashUseTheTypeMembers )
{
    const ReflectValueOps& ops = ReflectValueOpsOf<HashedValueTestState>::kOps;
    HashedValueTestState          value{ 7 };
    SW_EXPECT_EQUAL( string( "7" ), ops._pToText( &value ) );
    SW_EXPECT_EQUAL( string( "#7" ), ops._pToString( &value ) );
    SW_EXPECT_TRUE( ops._pAssign( &value, "12" ) );
    SW_EXPECT_EQUAL( 12, value._number );
    SW_EXPECT_FALSE( ops._pAssign( &value, "twelve" ) );
    SW_EXPECT_EQUAL( 12, value._number );

    SW_REQUIRE_TRUE( ops._pHashState != nullptr );
    Hasher folded;
    ops._pHashState( folded, &value, StateHashContextBase{} );
    SW_EXPECT_EQUAL( Hasher{}.add( uint8{ 12 } ).finish(), folded.finish() );
    SW_EXPECT_TRUE( ReflectValueOpsOf<UnhashedValueTestState>::kOps._pHashState == nullptr );
}

/**
 * @brief [ReflectValueOpsTest] 함수 표를 적은 서술자로 지은 형식은 구조체가 아니다 — 구조체로 세면 칸이 없는 값이 저장과 상태 해시에서 조용히 빠진다
 */
SW_TEST_CASE( ReflectValueOpsTest, TypeWithOpsIsNotAStruct )
{
    const TypeDesc plainDesc = TypeDesc::of<HashedValueTestState>( "HashedValueTestState", "sw::HashedValueTestState", "", "TestValueOps" );
    const TypeInfo plain{ plainDesc };
    SW_EXPECT_TRUE( plain.isStruct() );

    const TypeInfo value{ plainDesc.withValueOps( &ReflectValueOpsOf<HashedValueTestState>::kOps ) };
    SW_EXPECT_FALSE( value.isStruct() );
    SW_EXPECT_FALSE( value.isPrimitive() );
    const TypeInfo copied = value;
    SW_EXPECT_TRUE( copied._pValueOps == &ReflectValueOpsOf<HashedValueTestState>::kOps );
}

SW_TEST_FILE_END()
