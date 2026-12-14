// PackConfig — 팩 쿠킹 설정의 칸 사이 규칙(블록 크기 2 의 거듭제곱)과 메모리 상한이 읽을 때 걸린다(nogpu). 쿠킹이 한참 진행된 뒤 쓰기(`PackStreamWriter::open`)에서 지지 않게 한다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/PackConfig.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPackConfig )

using namespace sw;

namespace
{
    /** @brief 저장소의 팩 설정에서 `_compression` 칸 하나를 바꾼 글입니다. 읽지 못하면 빈 글입니다(부르는 쪽의 읽기가 진다). */
    string makePackConfigJSON( const utf8* pKey, uint64 value )
    {
        string text;
        if ( FileUtil::readTextFile( ProcessRoots::get()._project.join( PackConfig::kConfigFile.getPath() ), text ).has_value() == false )
            return string();
        JSONDocument document;
        if ( document.parse( text, "PackConfig.json" ) == false )
            return string();
        document.getRoot().get( "_compression" ).set( pKey ).setUint( value );
        return document.dump().value_or( string() );
    }
} // namespace

/**
 * @brief [PackConfigTest] 범위 안이지만 2 의 거듭제곱이 아닌 블록 크기는 설정 읽기가 거절한다
 * @details 변이: `PackConfig::validate` 가 `_compression.validate` 를 부르지 않으면 셋째 단언이 진다.
 */
SW_TEST_CASE( PackConfigTest, BlockSizeMustBeAPowerOfTwo )
{
    SW_REQUIRE_TRUE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_blockSize", kPackMinBlockSize ), "min block" ).has_value() );
    SW_REQUIRE_TRUE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_blockSize", kPackMaxBlockSize ), "max block" ).has_value() );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_blockSize", kPackMinBlockSize * 3 ), "three blocks" ).has_value() );
}

/** @brief [PackConfigTest] 쓰기 창 · 코덱 레벨은 상한이 있다 — 쓰기의 메모리가 설정 값의 몇 배라 끝없이 키우지 못한다 */
SW_TEST_CASE( PackConfigTest, WriteWindowAndLevelHaveAnUpperBound )
{
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" ); // 안쪽 칸이 범위 밖이면 바깥 칸 `_compression` 이 통째로 읽지 못한 값으로 남는다
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_writeWindowBytes", uint64{ 1 } << 40 ), "huge window" ).has_value() );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_level", 23 ), "level 23" ).has_value() );
}

SW_TEST_FILE_END()
