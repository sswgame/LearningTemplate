#pragma once
#include "Core/String/StringUtil.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief `ValidationContext` 결과를 로그 id 로 세는 테스트 창구입니다. 칸이 공개(`getIssues`)라 `friend` 는 필요 없다(운영 코드가 부르지 않아 멤버를 지웠다). */
    struct ValidationContextTestAccess
    {
        /** @brief 로그 id 가 @p pLogID 인 결과의 수입니다. 글자로 대조한다(같은 id 도 번역 단위마다 주소가 다를 수 있다). 테스트가 글 대신 id 로 센다. */
        [[nodiscard]] static uint32 countWithLogID( const ValidationContext& context, const utf8* const pLogID )
        {
            uint32 count = 0;
            for ( const ValidationIssue& issue : context.getIssues() )
            {
                if ( issue._pLogID != nullptr && StringUtil::equals( issue._pLogID, pLogID ) )
                    ++count;
            }
            return count;
        }
    };
} // namespace sw
