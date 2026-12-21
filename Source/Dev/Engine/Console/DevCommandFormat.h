#pragma once

#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

namespace sw
{
    /**
     * @brief 서식으로 개발 명령 결과를 만듭니다. 호출부마다 `StringBuilder` 를 만들어 `toString()` 을 `make` · `ok` 에 넘기지 않는다.
     * @details `DevCommandFailure` · `DevCommandReply` 의 멤버로 둘 수 없다: 레지스트리 헤더는 127 곳이 include 하므로 서식 헤더를 끌어오지 않는다.
     * 서식 인자를 받는 가변 템플릿은 .cpp 에 둘 수 없어, 서식을 쓰는 .cpp 만 이 헤더를 include 한다.
     */
    struct DevCommandFormat
    {
        /** @brief 서식 글을 이유로 한 실패를 만듭니다. `return DevCommandFormat::fail( "...%#", x );` */
        template <typename... Args>
        [[nodiscard]] static unexpected<DevCommandFailure> fail( string_view format, Args&&... args )
        {
            DevCommandFailure failure;
            StringBuilder<>::appendFormatTo( failure._reason, format, args... );
            return unexpected<DevCommandFailure>( std::move( failure ) );
        }

        /** @brief 서식 글을 답으로 한 성공을 만듭니다. */
        template <typename... Args>
        [[nodiscard]] static DevCommandReply ok( string_view format, Args&&... args )
        {
            string text;
            StringBuilder<>::appendFormatTo( text, format, args... );
            return DevCommandReply::ok( std::move( text ) );
        }
    };
} // namespace sw
