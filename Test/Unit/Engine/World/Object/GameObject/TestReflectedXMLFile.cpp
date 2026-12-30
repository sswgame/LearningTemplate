// ReflectedXMLFileTest — desc 읽기(`loadDesc*`)는 엄격 읽기가 지면 부르기 전 값을 그대로 둔다(nogpu).
#include "pch.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 칸 둘인 일반 desc 입니다(검사 · 읽은 뒤 단계 없음 — `loadDesc*` 로 읽힌다). */
    REFLECT()
    struct ReflectedXMLFileTestDesc
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _width = 1.0f;

        PROPERTY()
        int32 _count = 0;
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestReflectedXMLFile )

using namespace sw;

/**
 * @brief [ReflectedXMLFileTest] 모르는 칸에서 진 읽기 뒤 desc 와 원문의 `_base` 출력은 부르기 전 값이다(출력이 에셋의 칸을 가리켜도 그 칸만 비지 않는다)
 * @details 변이: `readStaged` 를 빼고 대상에 바로 읽으면 앞 칸(`_width`)이 800 으로 남아 단언이 진다.
 */
SW_TEST_CASE( ReflectedXMLFileTest, FailedStrictReadKeepsTheDesc )
{
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    ReflectedXMLFileTestDesc desc;
    desc._width                   = 1234.0f;
    desc._count                   = 7;
    string                 baseID = "kept/from/before.xml";
    ReflectedXMLReadParams params;
    params._pOutBaseID = &baseID;

    SW_EXPECT_FALSE( ReflectedXMLFile::loadDescFromDetachedText( "<ReflectedXMLFileTestDesc _width=\"800\" _noSuchKey=\"1\" _count=\"3\" />", "typo", desc, params ) );
    SW_EXPECT_EQUAL( 1234.0f, desc._width );
    SW_EXPECT_EQUAL( 7, desc._count );
    SW_EXPECT_EQUAL( string( "kept/from/before.xml" ), baseID );

    SW_EXPECT_TRUE( ReflectedXMLFile::loadDescFromDetachedText( "<ReflectedXMLFileTestDesc _width=\"800\" />", "right", desc ) );
    SW_EXPECT_EQUAL( 800.0f, desc._width );
    SW_EXPECT_EQUAL( 0, desc._count ); // 다 읽으면 적지 않은 칸은 형식 기본값이다(새 desc 에 읽어 옮긴다)
}

SW_TEST_FILE_END()

#include "TestReflectedXMLFile.cpp.gen.inl"
