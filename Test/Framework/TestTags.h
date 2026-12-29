/**
 * @file TestTags.h
 * @brief 테스트가 쓰는 태그를 태그 등록 표에 선언합니다. 런타임 코드는 팩의 태그 표(`*.tags.xml`)가 선언한 태그만 찾는다(`TagRegistry`).
 * @details 테스트 전용 이름(`Test.State.Wet`)은 엔진 표에 두지 않고 쓰는 케이스가 여기서 선언한다. 선언은 더하기만 하므로 같은 이름을 여러 케이스가 선언해도 된다.
 *          선언되지 않은 이름의 판정(로드 오류)을 보는 케이스는 어느 케이스도 선언하지 않는 이름을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestRunner.h"

namespace sw::test
{
    /** @brief 점으로 나뉜 전체 이름 @p fullName 의 태그를 부모부터 차례로 선언하고 돌려줍니다(`Test.State.Wet` 은 `Test` · `Test.State` 도 선언한다). */
    inline TagID TestRunner::declareTestTag( string_view fullName )
    {
        TagID tag{};
        StringUtil::forEachToken( fullName, ".", [&tag]( string_view part )
        {
            const expected<DeclaredNameResult<TagID>> declared = TagRegistry::declare( tag, part );
            SW_ASSERT( declared.has_value() && "a test tag name part is invalid or collides" );
            tag = declared.has_value() ? declared->_name : TagID{};
        } );
        return tag;
    }
} // namespace sw::test

namespace sw
{
    /** @brief 테스트 글자 태그입니다. 선언하고 돌려준다(`"Test.Key"_tag`). 런타임 코드에는 이 리터럴이 없다 — 코드가 아는 태그는 `TagRegistry::requireNative` 로 찾는다. */
    inline TagID operator""_tag( const utf8* pName, size_t characterCount )
    {
        return test::TestRunner::declareTestTag( string_view( pName, characterCount ) );
    }
} // namespace sw
